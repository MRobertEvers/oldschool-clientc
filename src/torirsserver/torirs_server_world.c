/*
 * The mock's game state: the tick, the player, the npcs, the containers.
 *
 * Modelled on how xrsps-typescript's server is put together (server/src/game):
 * a fixed 600 ms tick drives everything, actors hold a queue of pending tiles
 * rather than a position delta, and idle npcs re-roll a roam every 15-30 ticks
 * within a radius of where they spawned. Nothing here predicts: a click
 * produces a queue, the queue produces one step per tick, and the step only
 * becomes visible once PLAYER_INFO says so.
 *
 * Coordinates are absolute tiles throughout. The conversion to the scene-local
 * form the info streams carry happens in torirs_server_encode.c, which is the only
 * place that needs to know about the origin zone.
 *
 * `--selftest` used to live at the bottom of this file and is now
 * torirs_server_world_selftest.c; what it reaches in here is declared in
 * torirs_server_world_internal.h and nowhere else.
 */
#include "mem/torirs_mem.h"
#include "torirs_server.h"
#include "torirs_server_recording.h"
#include "torirs_server_debug.h"
#include "torirs_server_gwd_manifest.gen.h"
#include "torirs_server_music_regions.gen.h"

#include "torirs_server_container.h"
#include "torirs_server_shop.h"
#include "torirs_server_content.h"
#include "torirs_server_db.h"
#include "torirs_server_equipment.h"
#include "torirs_server_friends.h"
#include "torirs_server_friendchat.h"
#include "torirs_server_ids.h"
#include "torirs_server_runenergy.h"
#include "torirs_server_save.h"
#include "torirs_server_hiscoreslog.h"
#include "torirs_server_auth.h"
#include "torirs_server_session.h"
#include "torirs_server_scene.h"
#include "torirs_server_servcache.h"
#include "torirs_server_control.h"
#include "torirs_server_world_internal.h"
#include "torirs_server_revconfig.h"
#include "3rd/ini/ini.h"
#include "streams/face_write.h"
#include "torirsserver/wire/core/wire_if_inbound.h"
#include "torirsserver/wire/core/wire_in.h"
#include "world/map/collision_map.h"
/* `torirs_server_scene.h` only forward-declares `struct ToriRS_FeatureTable`, so
 * reading a field off `ToriRSServer_SceneFeatures()` needs the definition. */
#include "features/features.h"
#include "ss_trigger.h"
#include "ss_meta.h"
#include "ssvm.h"
#include "ssvm_provider.h"

#include "net/jbase37.h"
#include "net/rev/pktnames.h"
#include "net/chat_huffman.h"
#include "net/torirs_control.h"

#include "rsprot_buf.h"

#include <rscache.h>
#include <xtea_config.h>

#include <assert.h>
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

/* The tile a session logs in on. See ToriRSServer_WorldSetHome. */
int g_home_x = 3222;
int g_home_z = 3218;
/* And the tile a character with no save file starts on. Defaults to the home
 * tile so that a world booted without ToriRSServer_BootDefaults -- the selftest
 * is one -- behaves exactly as it did before Tutorial Island existed. */
int g_tutorial_home_x = 3222;
int g_tutorial_home_z = 3218;

static void
ToriRSServer_WorldBuildEntities(struct ToriRSServer* srv);

/* Declared up here because the scene rebuild — the one place a window moves —
 * is a thousand lines above where the roster lives. */
static void
world_static_npcs_sync(struct ToriRSServer* srv);

static void
world_static_npcs_reset(void);

/* And the loc replay, for the same reason: the square load hook sits with the
 * rebuild machinery, the ZoneMap replay sits with the loc mutations. */
struct ToriRSServerZoneLoc;
/* A box of tiles, inclusive: the map square that just loaded. */
struct WorldTileBox
{
    int x0;
    int z0;
    int x1;
    int z1;
};
static void
reapply_loc(
    struct ToriRSServerZoneLoc* loc,
    void* user);

static void
ToriRSServer_WorldLoginFinish(struct ToriRSServerPlayer* player);
static void
world_resume_finish(struct ToriRSServerPlayer* player);
static void
world_send_varps_full(struct ToriRSServerPlayer* player);

/* Where the scene reads its map squares from. Set once beside the other cache
 * loaders; kept here rather than threaded through every rebuild path because
 * the mock opens exactly one cache. */
static char g_cache_dir[512] = TORIRSSERVER_CACHE_DIR_DEFAULT;

void
ToriRSServer_WorldSetCacheDir(const char* dir)
{
    snprintf(g_cache_dir, sizeof(g_cache_dir), "%s", dir);
}

const char*
ToriRSServer_WorldCacheDir(void)
{
    return g_cache_dir;
}

/* Everything the world derives from its client cache handle, once it holds
 * one: the profile, the map keys beside it, the vessel configs. */
static void
cache_attach(
    struct ToriRSServer* srv,
    const char* resolved)
{
    struct RSCache profile = ToriRSServer_CacheProfile();
    char keys[1100];
    int key_count;

    RSCache_Dat2DiskSetProfile(srv->cache, &profile);

    /* The map archives are encrypted at some revisions; the keys sit beside
     * the cache, in the file the client reads. rscache keeps them globally.
     * They were reloaded on every square the scene built. */
    snprintf(keys, sizeof(keys), "%s/xteas.json", resolved);
    key_count = RSCache_XteaConfigLoadKeys(keys);
    if( key_count < 0 && getenv("TORIRSSERVER_VERBOSE") )
        fprintf(stderr, "torirsserver: no %s — an encrypted map square will not decode\n",
                keys);

    ToriRSServer_VesselConfigsLoad(srv->cache);
}

int
ToriRSServer_CacheOpen(
    struct ToriRSServer* srv,
    const char* cache_dir)
{
    struct ToriRSServerCache* running = ToriRSServer_ServCacheRunning();
    char resolved[1024];

    assert(srv);
    assert(cache_dir);
    /* One handle per server: a second open would leak the first. */
    assert(!srv->cache);

    /* Booted from a server cache: the client cache the boot checked its stamp
     * against, opened while it held both locks, is the world's. Opening the
     * directory again could read the next build's (torirs_server_servcache.h,
     * "The running cache"). */
    if( running && running->client_disk )
    {
        snprintf(resolved, sizeof(resolved), "%s", running->client_dir);
        srv->cache = ToriRSServer_ServCacheTakeClient(running);
        cache_attach(srv, resolved);
        return 1;
    }

    snprintf(resolved, sizeof(resolved), "%s", cache_dir);
    srv->cache = RSCache_Dat2DiskNewReadOnlyFromDirectory(resolved);
    if( !srv->cache )
    {
        /* Run from src/ or from the repo root: the one ../ fallback every
         * cache reader here used to carry for itself. */
        snprintf(resolved, sizeof(resolved), "../%s", cache_dir);
        srv->cache = RSCache_Dat2DiskNewReadOnlyFromDirectory(resolved);
    }
    if( !srv->cache )
    {
        fprintf(stderr,
                "torirsserver: no cache at %s — no collision (walk through walls), no map "
                "instances, no vessels\n",
                cache_dir);
        return 0;
    }
    cache_attach(srv, resolved);
    return 1;
}

void
ToriRSServer_CacheAdopt(
    struct ToriRSServer* srv,
    struct RSCache_Dat2Disk* disk,
    const char* resolved)
{
    assert(srv);
    assert(disk);
    assert(resolved);
    ToriRSServer_CacheClose(srv);
    srv->cache = disk;
    cache_attach(srv, resolved);
}

void
ToriRSServer_CacheClose(struct ToriRSServer* srv)
{
    assert(srv);
    ToriRSServer_VesselConfigsFree();
    RSCache_Dat2DiskFree(srv->cache);
    srv->cache = NULL;
}

int
ToriRSServer_CacheReopen(struct ToriRSServer* srv)
{
    assert(srv);
    ToriRSServer_CacheClose(srv);
    return ToriRSServer_CacheOpen(srv, g_cache_dir);
}


/*
 * xorshift32 over ONE stream: a session replays identically for a given seed,
 * which matters when a screenshot test has to land on the same frame twice.
 *
 * Which stream is the whole point -- see `struct ToriRSServerRandomStream`
 * (torirs_server.h). An npc's roll takes the npc's, a player's the player's,
 * and only a draw no entity owns takes `srv->world_random`.
 */
static uint32_t
next_random(struct ToriRSServerRandomStream* stream)
{
    uint32_t x = stream->engine;

    assert(stream->seeded);
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    stream->engine = x;
    return x;
}

static int
random_range(
    struct ToriRSServerRandomStream* stream,
    int lo,
    int hi)
{
    if( hi <= lo )
        return lo;
    return lo + (int)(next_random(stream) % (uint32_t)(hi - lo + 1));
}

/* splitmix64's finaliser: spreads a small identity key (neighbouring tiles,
 * consecutive names) over the whole state so two npcs a tile apart do not
 * start on correlated sequences. */
static uint64_t
random_mix(uint64_t key)
{
    key += 0x9e3779b97f4a7c15ull;
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ull;
    key = (key ^ (key >> 27)) * 0x94d049bb133111ebull;
    return key ^ (key >> 31);
}

uint64_t
ToriRSServer_RandomScriptSeed(uint64_t seed)
{
    /* SSVM_EnvSeed's scramble (serverscript/ssvm.c), java.util.Random's
     * setSeed: (seed ^ 0x5DEECE66D) & ((1 << 48) - 1). */
    return (seed ^ 0x5DEECE66Dull) & ((1ull << 48) - 1);
}

static void
random_seed(
    struct ToriRSServerRandomStream* stream,
    uint64_t key)
{
    uint64_t mixed = random_mix(key);
    uint32_t engine = (uint32_t)(mixed >> 32);

    /* xorshift32 has one fixed point, and it is 0. */
    if( engine == 0 )
        engine = 0x5eed1234u;
    stream->engine = engine;
    stream->script = ToriRSServer_RandomScriptSeed(random_mix(mixed));
    stream->seeded = 1;
}

/*
 * What an npc IS, as a spawn key: its spawn tile and plane and its type. The
 * slot is deliberately not in it -- a spawn row added anywhere shifts every
 * later slot. Bit 62 keeps every key nonzero (0 is `npc_seed_lives`' empty).
 */
static uint64_t
npc_spawn_key(const struct ToriRSServerNpc* npc)
{
    return ((uint64_t)(uint32_t)npc->spawn_x & 0x3fffu) |
           (((uint64_t)(uint32_t)npc->spawn_z & 0x3fffu) << 14) |
           (((uint64_t)(uint32_t)npc->spawn_level & 0x3u) << 28) |
           (((uint64_t)(uint32_t)npc->spawn_type & 0xffffu) << 30) | (1ull << 62);
}

/* The `npc_seed_lives` entry for `key`, or NULL when it has none and `add` is
 * false. With `add`, a key with no entry takes the first empty one in its probe
 * window, or recycles its home entry when the window is full. */
static uint32_t*
npc_seed_lives_find(
    struct ToriRSServer* srv,
    uint64_t key,
    int add)
{
    enum
    {
        PROBE = 16
    };
    uint32_t home = (uint32_t)(random_mix(key) % TORIRSSERVER_NPC_SEED_LIVES);

    for( uint32_t i = 0; i < PROBE; i++ )
    {
        uint32_t at = (home + i) % TORIRSSERVER_NPC_SEED_LIVES;

        if( srv->npc_seed_lives[at].key == key )
            return &srv->npc_seed_lives[at].lives;
        if( srv->npc_seed_lives[at].key == 0 )
        {
            if( !add )
                return NULL;
            srv->npc_seed_lives[at].key = key;
            srv->npc_seed_lives[at].lives = 0;
            return &srv->npc_seed_lives[at].lives;
        }
    }
    if( !add )
        return NULL;
    srv->npc_seed_lives[home].key = key;
    srv->npc_seed_lives[home].lives = 0;
    return &srv->npc_seed_lives[home].lives;
}

/*
 * An npc's stream, from what the npc IS rather than where it sits in the pool:
 * its spawn key, how many live npcs already stand on that same key (two
 * identical rows on one tile, or a boss spawning three adds on its own tile,
 * must not walk in lockstep), and how many have LEFT it (its life): the fifth
 * `::spawn imp` on a tile is not the first one again. A first life on a key
 * seeds exactly as it did before lives were counted.
 */
static void
npc_random_seed(
    struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc)
{
    uint64_t spawn_key = npc_spawn_key(npc);
    uint64_t key;
    uint64_t ordinal = 0;
    uint32_t* lives;

    /* One pass over the npc pool per spawn -- not per tick. */
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        const struct ToriRSServerNpc* other = &srv->npcs[slot];

        if( other == npc || !other->active )
            continue;
        if( other->spawn_x == npc->spawn_x && other->spawn_z == npc->spawn_z &&
            other->spawn_level == npc->spawn_level && other->spawn_type == npc->spawn_type )
            ordinal++;
    }
    key = spawn_key | ((ordinal & 0xffffu) << 46);
    lives = npc_seed_lives_find(srv, spawn_key, 0);
    if( lives && *lives > 0 )
        key = random_mix(key) + (uint64_t)*lives * 0x9e3779b97f4a7c15ull;
    /* The run's seed on top of what the npc is: two npcs in one run still
     * differ by tile, ordinal and life, and one npc differs run name to run
     * name. 0 leaves the key -- and the stream -- exactly as it was. */
    key ^= srv->npc_run_seed;
    random_seed(&npc->random, key);
}

uint64_t
ToriRSServer_NpcRunSeedFromName(const char* name)
{
    /* FNV-1a 64 over the case-folded name, then the splitmix finaliser. */
    uint64_t hash = 0xcbf29ce484222325ull;

    assert(name);
    for( const char* at = name; *at; at++ )
    {
        hash ^= (uint64_t)(unsigned char)tolower((unsigned char)*at);
        hash *= 0x100000001b3ull;
    }
    hash = random_mix(hash);
    /* 0 means "no run seed" (`ToriRSServer.npc_run_seed`). */
    return hash != 0 ? hash : 1;
}

/*
 * `ToriRSServer.npc_run_seed` from the environment: TORIRSSERVER_RUN_NAME
 * (the quest gate sets it to the hosting account), or 0 -- the old
 * tile-and-life streams -- when it is unset, empty, or TORIRS_NPC_SEED_LEGACY=1
 * asks for them.
 */
static uint64_t
npc_run_seed_from_env(void)
{
    const char* legacy = getenv("TORIRS_NPC_SEED_LEGACY");
    const char* name = getenv("TORIRSSERVER_RUN_NAME");
    uint64_t seed;

    if( legacy && legacy[0] && strcmp(legacy, "0") != 0 )
    {
        fprintf(stderr, "torirsserver: npc seed LEGACY (TORIRS_NPC_SEED_LEGACY=%s): "
                        "spawn tile and life only\n", legacy);
        return 0;
    }
    if( !name || !name[0] )
        return 0;
    seed = ToriRSServer_NpcRunSeedFromName(name);
    fprintf(stderr, "torirsserver: npc seed from run name \"%s\" (0x%016llx)\n", name,
            (unsigned long long)seed);
    return seed;
}

struct ToriRSServerRandomStream*
ToriRSServer_WorldPlayerRandom(struct ToriRSServerPlayer* player)
{
    assert(player);
    if( !player->random.seeded )
    {
        /* The account, not the slot: a second login ahead of this one must not
         * change this player's fights. A nameless player is only ever a
         * selftest fixture, and its slot is all the identity it has. */
        uint64_t key = player->name37 != 0 ? (uint64_t)player->name37
                                           : (uint64_t)(uint32_t)player->pid | (1ull << 63);

        random_seed(&player->random, key);
    }
    return &player->random;
}

int
ToriRSServer_RandomFrom(
    struct ToriRSServerRandomStream* stream,
    int lo,
    int hi)
{
    assert(stream);
    return random_range(stream, lo, hi);
}

/*
 * One axis of a wanderer's offset: uniform over -range..range.
 *
 * LostCity (engine/src/engine/entity/Npc.ts:700-701) rounds
 * `Math.random() * (range * 2) - range`, which gives the two end values half
 * the weight of an interior one. Jagex does not: the Colosseum lobby's Glory
 * (wanderrange 2, alone in a walled box) visits its tiles as a uniform draw
 * predicts (chi-square 5.9 over 16 tiles, 17,683 recorded steps; the rounded
 * draw 142.9) and so does the gladiator wandering alone at 1811,9519 (49 against
 * 79): docs/rsprox-analysis/colosseum, q_wander_sim2.py. The draw is 24 bits of
 * the xorshift stream: floor(u * (2r + 1)) - r with u = v / 2^24.
 */
static int
npc_wander_offset(
    struct ToriRSServerNpc* npc,
    int range)
{
    uint64_t v = (uint64_t)(next_random(&npc->random) >> 8);

    assert(range >= 0);
    return (int)((v * (uint64_t)(range * 2 + 1)) >> 24) - range;
}

int
ToriRSServer_Random(
    struct ToriRSServer* srv,
    int lo,
    int hi)
{
    return random_range(&srv->world_random, lo, hi);
}

/*
 * When an npc that has just appeared may first consider roaming.
 *
 * Spread over a window rather than set to a fixed delay so a room full of npcs
 * spawned on one tick does not step in unison. Exported because a respawn is the
 * same event as a spawn from the roamer's point of view, and torirs_server_combat.c
 * was answering it with `TORIRSSERVER_ATTACK_SPEED` — a different quantity that
 * happened to be a plausible number of ticks.
 */
void
ToriRSServer_WorldNpcRoamStagger(
    struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc)
{
    npc->next_roam_tick = srv->tick + random_range(&npc->random, 5, 30);
}

static void
say(
    struct ToriRSServer* srv,
    const char* fmt,
    ...)
{
    char text[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    ToriRSServer_SendMessage(srv->active_player, text);
}

/* ------------------------------------------------------------------ */
/* Containers                                                          */
/* ------------------------------------------------------------------ */

/*
 * Write one backpack cell.
 *
 * `count <= 0` empties it rather than parking an obj there at zero: the
 * backpack's occupancy test is `obj_id >= 0` everywhere that counts free slots
 * (`ToriRSServer_ContainerAdd`, `inv_freespace`, `inv_free_slots`), so a cell
 * holding zero of something is full and empty at once — and for an unstackable
 * it is dead for good, since the add loop only writes cells whose obj_id is
 * negative. torirs_server_bank.c's `inv_write` is the same writer with the same rule;
 * see SS_OP_INV_SETSLOT's header (torirs_server_scripts.c) for the whole shape.
 *
 * The two containers that do legitimately hold an obj at zero — bank
 * placeholders, shop baseline lines — are not the backpack and do not come
 * through here.
 */
void
inv_set(
    struct ToriRSServerPlayer* player,
    int slot,
    int obj_id,
    int count)
{
    if( slot < 0 || slot >= TORIRSSERVER_INV_SLOTS )
        return;
    if( obj_id < 0 || count <= 0 )
    {
        player->inv[slot].obj_id = -1;
        player->inv[slot].count = 0;
        for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
        {
            player->inv[slot].var_key[v] = -1;
            player->inv[slot].var_val[v] = 0;
        }
    }
    else
    {
        if( player->inv[slot].obj_id != obj_id )
        {
            for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
            {
                player->inv[slot].var_key[v] = -1;
                player->inv[slot].var_val[v] = 0;
            }
        }
        player->inv[slot].obj_id = obj_id;
        player->inv[slot].count = count;
    }
    player->inv_dirty |= 1u << slot;
}

void
worn_set(
    struct ToriRSServerPlayer* player,
    int slot,
    int obj_id,
    int count)
{
    if( slot < 0 || slot >= TORIRSSERVER_WORN_SLOTS )
        return;
    if( obj_id < 0 )
    {
        player->worn[slot].obj_id = -1;
        player->worn[slot].count = 0;
        for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
        {
            player->worn[slot].var_key[v] = -1;
            player->worn[slot].var_val[v] = 0;
        }
    }
    else
    {
        if( player->worn[slot].obj_id != obj_id )
        {
            for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
            {
                player->worn[slot].var_key[v] = -1;
                player->worn[slot].var_val[v] = 0;
            }
        }
        player->worn[slot].obj_id = obj_id;
        player->worn[slot].count = count;
    }
    player->worn_dirty |= 1u << slot;
    player->masks |= TORIRSSERVER_PMASK_APPEARANCE;
}

int
inv_first_free(const struct ToriRSServerPlayer* player)
{
    for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
        if( player->inv[i].obj_id < 0 )
            return i;
    return -1;
}

/* `inv_stack_slot` was here — "the slot already holding a stack of this obj".
 * `interaction_engine_obj` was its last caller and went with the `opobj`
 * fallback; the same rule now lives once, in `ToriRSServer_ContainerAdd`
 * (torirs_server_container.c), which is `Inventory.add` and is what `obj_takeitem`
 * and `inv_add` both go through. Two copies of a stacking rule is how the two
 * came to disagree in the first place. */

/* ------------------------------------------------------------------ */
/* Equipment                                                           */
/* ------------------------------------------------------------------ */

/* Take the item off worn slot `slot` and put it back in the backpack. */
void
unequip_slot(
    struct ToriRSServer* srv,
    int slot)
{
    int32_t arg;

    /*
     * Content's `[proc,unequip]` owns the move, the message, ~update_bas and
     * ~combat_weapon_category_sync. The worn-tab click and the selftest both
     * land here; naming the proc is the same debt as ToriRSServer_Say — the worn
     * path is still engine-entered until every client click is an IF_BUTTON.
     */
    if( slot < 0 || slot >= TORIRSSERVER_WORN_SLOTS )
        return;
    arg = (int32_t)slot;
    if( !ToriRSServer_ScriptsRunProc(srv, "[proc,unequip]", &arg, 1) )
    {
        /* No content pack: keep the physical move so headless boots still work. */
        struct ToriRSServerPlayer* player = srv->active_player;
        int obj_id = player->worn[slot].obj_id;
        int dest;

        if( obj_id < 0 )
            return;
        dest = inv_first_free(player);
        if( dest < 0 )
            return;
        inv_set(player, dest, obj_id, player->worn[slot].count);
        worn_set(player, slot, -1, 0);
    }
}

/* ------------------------------------------------------------------ */
/* Movement                                                            */
/* ------------------------------------------------------------------ */

/* Drop whatever route the player was walking. */
void
ToriRSServer_WorldStepsClear(struct ToriRSServerPlayer* player)
{
    player->waypoint_index = -1;
}

void
steps_clear(struct ToriRSServerPlayer* player)
{
    ToriRSServer_WorldStepsClear(player);
}

/*
 * The interaction fired (or was given up) and the walk toward it is over:
 * drop the route AND the destination flag that named it.
 *
 * LostCity `Player.tryInteract` clears the waypoints when an op or ap trigger
 * runs, `processInteraction` calls `unsetMapFlag()` (clearWaypoints + the
 * UnsetMapFlag packet) when the target no longer validates, and again at the
 * end of the tick whenever the route is empty after a step (Player.ts
 * 1258-1262, 1310-1313, 2249). The reference never routes at click time --
 * `OpNpcTHandler` / `P_OPNPCT` only latch the interaction, and a route exists
 * only once `pathToPathingTarget` ran because the interaction could NOT fire --
 * so an interaction that resolves in range leaves no flag behind. This server
 * sends SET_MAP_FLAG the moment a route is queued (the click, and every
 * `p_opnpc`/`p_opnpct` re-arm), so a cast or a bow that fires from range
 * before a step is taken used to leave that flag standing on the far tile:
 * the arrival block in advance_player only takes it down after a step or on
 * the flag's own tile, and api_drive.player_idle read "not idle" for a whole
 * magic fight (seam22, build/quest_gate/s22cast_after4).
 */
static void
route_abandoned(struct ToriRSServerPlayer* player)
{
    assert(player);
    steps_clear(player);
    if( player->dest_x >= 0 || player->dest_z >= 0 )
        player->clear_map_flag = 1;
    player->dest_x = -1;
    player->dest_z = -1;
}

/*
 * LostCity's `player.delayed`: a script of this player's own is parked on
 * `p_delay`/`p_arrivedelay` and has not resumed yet.
 *
 * Two halves, because the reference's flag outlives the tick count by the
 * width of one phase. `P_DELAY` sets `delayed = true` (PlayerOps.ts:376-380)
 * and only `World.processPlayers` clears it, right before it resumes the
 * script (World.ts:693) -- AFTER `processClientsIn` has read the tick's
 * packets. So a click that arrives on the tick the delay ends is still
 * refused there. `srv->tick < delayed_until` alone would accept it and start
 * a trigger on top of the parked script one phase early; the parked SUSPENDED
 * state is what says "not resumed yet". A dialogue wait (PAUSEBUTTON,
 * COUNTDIALOG, NAMEDIALOG) is not a delay: the reference answers a click
 * during one by closing the dialogue (`clearPendingAction` -> `closeModal`),
 * which this engine already does.
 */
static int
player_delayed(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player)
{
    assert(srv);
    assert(player);
    if( srv->tick < player->delayed_until )
        return 1;
    return player->active_script && player->active_script->execution == SSVM_SUSPENDED;
}

int
ToriRSServer_PlayerDelayed(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player)
{
    return player_delayed(srv, player);
}

/*
 * An interface click that would START a content script, arriving while the
 * player is delayed: refuse it, and say so in the verbose log.
 *
 * LostCity's IfButtonHandler runs the `[if_button]` script with protected
 * access (`root.overlay == false`), and `Player.runScript` returns -1 without
 * running it when `this.delayed` (Player.ts:2174-2178). A resume button is
 * forced through and is not asked here -- nothing can be waiting on one while
 * the only parked script is the delayed one. Returns 1 when refused.
 *
 * The click's own clientscript has already run on the client, and a toggle
 * flips its varp there before the packet is sent (the Run orb's
 * option_run_handle_event_7557 writes option_run). Refusing the click alone
 * left that prediction standing: a lit Run orb on a walking player until the
 * next accepted click. VARP_SYNC takes every such prediction back.
 */
static int
if_button_refused_while_delayed(
    struct ToriRSServer* srv,
    int uid,
    const char* what)
{
    assert(srv);
    assert(srv->active_player);
    if( !player_delayed(srv, srv->active_player) )
        return 0;
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- %s %d:%d refused: player is delayed (p_delay)\n", what,
                uid >> 16, uid & 0xffff);
    ToriRSServer_SendVarpSync(srv->active_player);
    return 1;
}

/*
 * The part of player_lock that is about the actor, not the packet stream.
 *
 * Keep this separate from clear_pending_action: that function closes modals
 * and can release the active script, while the script which called
 * player_lock must keep executing (and its queued successors must keep
 * draining). A time-stopped player gives up only the route/interaction they
 * could otherwise continue without sending another packet.
 */
static void
player_cancel_locked_actions(struct ToriRSServerPlayer* player)
{
    int had_route;

    assert(player);
    had_route = player->waypoint_index >= 0 || player->dest_x >= 0 || player->dest_z >= 0;
    steps_clear(player);
    player->dest_x = -1;
    player->dest_z = -1;
    player->face_target_x = -1;
    player->face_target_z = -1;
    if( had_route )
        player->clear_map_flag = 1;
    ToriRSServer_CombatStopPlayerAt(player);
}

/*
 * What a stun cancels the moment it lands.
 *
 * The same route/facing teardown a lock does, plus the latched interaction —
 * `player_cancel_locked_actions` leaves that to the lock's own gate, which a
 * stun does not go through. Without the interaction clear, a stunned player
 * with a pending "Attack" resumed it the instant the stun expired, having
 * queued it during the stun.
 */
void
ToriRSServer_WorldStunInterrupt(struct ToriRSServerPlayer* player)
{
    assert(player);
    player_cancel_locked_actions(player);
    player->interaction.kind = TORIRSSERVER_INTERACT_NONE;
    player->interaction.npc_slot = -1;
}

void
ToriRSServer_WorldPlayerLock(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;

    assert(srv);
    player = srv->active_player;
    assert(player);
    player->action_locked = 1;
    player_cancel_locked_actions(player);
}

void
ToriRSServer_WorldPlayerUnlock(struct ToriRSServer* srv)
{
    assert(srv);
    assert(srv->active_player);
    srv->active_player->action_locked = 0;
}

static int
player_has_waypoints(struct ToriRSServerPlayer const* player)
{
    return player->waypoint_index >= 0;
}

/*
 * `Player.blockWalkFlag()` — `BLOCK_NPC_AND_PLAYERS`, and nothing else.
 *
 * Not NPC_OCC: a player walks *through* an ordinary npc and is stopped only by
 * the ones that hard-block, which is `blockwalk=all` (`npc_occupancy_mask`) and
 * the default is `blockwalk=npc`. NPC_OCC is the npcs' own affair — it is what
 * keeps them from standing on each other.
 *
 * Reading NPC_OCC here was invisible for as long as a scene rebuild silently
 * threw every occupancy bit away; re-stamping them (world_occupancy_restamp)
 * turned it into a player frozen behind the first npc on its route.
 */
int
player_travel_extra(void)
{
    return COLL_FLAG_BLOCK_NPC_AND_PLAYERS;
}

/*
 * player_travel_extra for this player's next step. A player standing under an
 * npc that blocks players (it walked onto them: Verzik's web walk) steps as
 * if it were not there until they are out from under it -- every tile around
 * them is its footprint, and refusing them all froze them in place. Their
 * route does the same (scene_player_enter_block).
 */
static int
player_step_extra(struct ToriRSServerPlayer const* player)
{
    assert(player);
    if( ToriRSServer_SceneTileFlags(player->level, player->x, player->z) &
        COLL_FLAG_BLOCK_NPC_AND_PLAYERS )
        return COLL_FLAG_OPEN;
    return player_travel_extra();
}

/*
 * `Npc.blockWalkFlag()`. `moverestrict=blocked` and `moverestrict=passthru`
 * both answer OPEN there: the npc respects no entity collision at all -- an
 * npc that lives where the map blocks (lava, water), and one that walks
 * through everybody (a boss: Bloat's lap, Verzik's web walk, every CoX boss).
 * passthru used to drop only PLAYER_OCC, so another npc still stopped a
 * passthru boss; LostCity's PASSTHRU is OPEN. Otherwise the hard blocks
 * always apply and blockwalk=none drops the npc half.
 *
 * `nomove` returns NULL there, meaning "clear the waypoints"; here the callers
 * answer that before stepping, so it falls through to the ordinary flags.
 */
int
npc_travel_extra(struct ToriRSServerNpc const* npc)
{
    int flag;

    assert(npc);
    if( npc->def && (npc->def->moverestrict == 1 /* blocked */ || npc->def->moverestrict == 6 /* passthru */) )
        return COLL_FLAG_OPEN;
    /* `npc_setpassthru`: the same answer for this npc alone, its type's
     * restriction (indoors, ...) still applying to the map. */
    if( npc->passthru )
        return COLL_FLAG_OPEN;

    flag = COLL_FLAG_BLOCK_NPC_AND_PLAYERS | COLL_FLAG_PLAYER_OCC;
    /* blockwalk=none: do not respect npc-occupancy. */
    if( npc->blockwalk != 0 )
        flag |= COLL_FLAG_NPC_OCC;
    return flag;
}

static int
npc_occupancy_mask(struct ToriRSServerNpc const* npc)
{
    int mask = 0;

    assert(npc);
    switch( npc->blockwalk )
    {
    case 1: /* NPC */
        mask = COLL_FLAG_NPC_OCC;
        break;
    case 2: /* ALL */
        mask = COLL_FLAG_NPC_OCC | COLL_FLAG_BLOCK_NPC_AND_PLAYERS;
        break;
    case 3: /* PLAYER */
        mask = COLL_FLAG_PLAYER_OCC;
        break;
    default: /* NONE */
        break;
    }
    if( npc->blocksight )
        mask |= COLL_FLAG_PROJ_BLOCK_ENTITY;
    return mask;
}

void
npc_set_occupancy(struct ToriRSServerNpc const* npc, int add)
{
    int mask;

    assert(npc);
    mask = npc_occupancy_mask(npc);
    if( mask == 0 )
        return;
    ToriRSServer_SceneChangeOccupancy(npc->level, npc->x, npc->z, npc->size, mask, add);
}

void
ToriRSServer_WorldNpcOccupancy(
    struct ToriRSServerNpc* npc,
    int add)
{
    npc_set_occupancy(npc, add);
}

/*
 * Released at the old mask and retaken at the new one, in that order, as
 * `npc_changetype_rehydrate` does for size: `npc_set_occupancy` derives the
 * mask from `npc->blockwalk`. The map's occupancy is bits, not counts, and it
 * is never rebuilt per tick -- only a scene build re-stamps it from the live
 * entities -- so a field changed without the release would leave the old
 * mask's bits on those tiles until the next rebuild.
 */
void
ToriRSServer_WorldNpcSetBlockwalk(
    struct ToriRSServerNpc* npc,
    int blockwalk)
{
    assert(npc);
    assert(blockwalk >= 0);
    assert(blockwalk <= 3);
    if( blockwalk == npc->blockwalk )
        return;
    npc_set_occupancy(npc, 0);
    npc->blockwalk = blockwalk;
    npc_set_occupancy(npc, 1);
}

void
player_set_occupancy(struct ToriRSServerPlayer const* player, int add)
{
    assert(player);
    ToriRSServer_SceneChangeOccupancy(
        player->level, player->x, player->z, 1, COLL_FLAG_PLAYER_OCC, add);
}

/*
 * Which move restriction an npc walks under — LostCity
 * `PathingEntity.getCollisionStrategy`, whose MoveRestrict ids the content tree
 * parses into `moverestrict` (fields/npc.ini).
 *
 * `nomove` has no collision type: it means the npc does not step at all, which
 * every caller answers before asking this (npc_walk_to / the wander roll). It
 * maps to NORMAL here so a stray call cannot silently make a stationary npc
 * walk through walls.
 */
static int
npc_collision_type(struct ToriRSServerNpc const* npc)
{
    assert(npc);
    if( !npc->def )
        return COLL_TYPE_NORMAL;
    switch( npc->def->moverestrict )
    {
    case 1: /* blocked */
        return COLL_TYPE_BLOCKED;
    case 2: /* blocked_normal */
        return COLL_TYPE_LINE_OF_SIGHT;
    case 3: /* indoors */
        return COLL_TYPE_INDOORS;
    case 4: /* outdoors */
        return COLL_TYPE_OUTDOORS;
    default: /* normal, nomove, passthru */
        return COLL_TYPE_NORMAL;
    }
}

/*
 * Re-stamp every entity's occupancy onto a freshly built collision map.
 *
 * `ToriRSServer_SceneBuild` re-reads the map squares, so the flags it hands back
 * describe the terrain and the locs and nothing else — every NPC_OCC /
 * PLAYER_OCC bit written since the last build is on the array it just freed.
 * Without this, the first tick after a scene re-centre lets npcs and players
 * walk through each other until each of them happens to move (a step clears the
 * old tile and sets the new one, so occupancy heals itself only where somebody
 * walks).
 *
 * Called by every caller of ToriRSServer_SceneBuild that has entities to re-stamp.
 * `ToriRSServer_WorldInit` does not: it builds before anything is placed.
 */
void
world_occupancy_restamp(struct ToriRSServer* srv)
{
    assert(srv);
    for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
    {
        struct ToriRSServerNpc const* npc = &srv->npcs[i];

        if( !npc->active || npc->death_tick >= 0 )
            continue;
        npc_set_occupancy(npc, 1);
    }
    for( int i = 0; i < srv->player_count; i++ )
    {
        struct ToriRSServerPlayer const* player = &srv->players[i];

        if( !player->active )
            continue;
        player_set_occupancy(player, 1);
    }
}

void
npc_queue_waypoint(struct ToriRSServerNpc* npc, int x, int z)
{
    assert(npc);
    npc->waypoints[0].x = (int16_t)x;
    npc->waypoints[0].z = (int16_t)z;
    npc->waypoint_index = 0;
    npc->waypoint_scripted = 0;
    npc->waypoint_routed = 0;
}

void
npc_clear_waypoints(struct ToriRSServerNpc* npc)
{
    assert(npc);
    npc->waypoint_index = -1;
}

/*
 * True when the greedy stepper cannot leave the current tile toward the active
 * waypoint. Used by interaction_continue_or_give_up to tell a real post-move
 * stall from a fresh walk_to_approach (steps_taken still 0, first step still
 * legal) — truncating that route to one tile is what broke run on op approaches.
 */
static int
player_waypoint_step_blocked(struct ToriRSServerPlayer const* player)
{
    int wp_x;
    int wp_z;
    int dx;
    int dz;
    int dir;
    int index;
    int extra = player_step_extra(player);

    if( player->waypoint_index < 0 )
        return 1;

    index = player->waypoint_index;
    wp_x = player->waypoints[index].x;
    wp_z = player->waypoints[index].z;
    if( wp_x == player->x && wp_z == player->z )
    {
        index--;
        if( index < 0 )
            return 1;
        wp_x = player->waypoints[index].x;
        wp_z = player->waypoints[index].z;
    }

    dx = wp_x > player->x ? 1 : (wp_x < player->x ? -1 : 0);
    dz = wp_z > player->z ? 1 : (wp_z < player->z ? -1 : 0);
    if( dx == 0 && dz == 0 )
        return 1;

    dir = ToriRSServer_StepDirection(dx, dz);
    if( dir >= 0 &&
        ToriRSServer_SceneCanStepExtra(player->level, player->x, player->z, dir, extra) )
        return 0;
    if( dx != 0 )
    {
        dir = ToriRSServer_StepDirection(dx, 0);
        if( dir >= 0 &&
            ToriRSServer_SceneCanStepExtra(player->level, player->x, player->z, dir, extra) )
            return 0;
    }
    if( dz != 0 )
    {
        dir = ToriRSServer_StepDirection(0, dz);
        if( dir >= 0 &&
            ToriRSServer_SceneCanStepExtra(player->level, player->x, player->z, dir, extra) )
            return 0;
    }
    return 1;
}

/*
 * Install waypoints from a walk-order path (path[0] = first tile from the player).
 * Mirrors PathingEntity.queueWaypoints: the array is stored dest-first, and
 * waypoint_index counts down from the tile nearest the player toward the
 * destination.
 *
 * Only corner tiles are stored — the last tile of each straight run, matching
 * LostCity PathFinder's backtrace and collision_route_backtrace. The greedy
 * stepper fills the gaps; aiming at a run-start instead would hand it a
 * mixed-axis delta past the corner and let it cut an unvalidated diagonal.
 *
 * Cap at TORIRSSERVER_WAYPOINT_MAX by dropping destination-end corners (the
 * reference pop()), so an over-long route stops short rather than beelining
 * through walls to the raw destination.
 */
static void
queue_path_as_waypoints(
    struct ToriRSServerPlayer* player,
    int const* path_x,
    int const* path_z,
    int steps)
{
    int turn_x[TORIRSSERVER_WAYPOINT_MAX];
    int turn_z[TORIRSSERVER_WAYPOINT_MAX];
    int turns = 0;

    player->waypoint_index = -1;
    if( steps <= 0 )
        return;

    for( int i = 0; i < steps; i++ )
    {
        int from_x = i == 0 ? player->x : path_x[i - 1];
        int from_z = i == 0 ? player->z : path_z[i - 1];
        int dx = path_x[i] - from_x;
        int dz = path_z[i] - from_z;
        int is_corner;

        if( i == steps - 1 )
            is_corner = 1;
        else
        {
            int next_from_x = path_x[i];
            int next_from_z = path_z[i];
            int next_dx = path_x[i + 1] - next_from_x;
            int next_dz = path_z[i + 1] - next_from_z;

            is_corner = (next_dx != dx || next_dz != dz);
        }

        if( !is_corner )
            continue;
        if( turns >= TORIRSSERVER_WAYPOINT_MAX )
            break;
        turn_x[turns] = path_x[i];
        turn_z[turns] = path_z[i];
        turns++;
    }

    /* Reverse into dest-first storage: waypoints[0] = destination,
     * waypoints[turns-1] = first tile to walk toward. */
    for( int i = 0; i < turns; i++ )
    {
        player->waypoints[i].x = (int16_t)turn_x[turns - 1 - i];
        player->waypoints[i].z = (int16_t)turn_z[turns - 1 - i];
    }
    player->waypoint_index = turns - 1;
}

/*
 * Tell the client where the route ends, or that there is none.
 *
 * The client latches a flag on every move click before the server sees it
 * (rev-239 Statics.method8546 and client.method2036 set client.field990/
 * field900 with the packet), so every move this server answers must answer
 * the flag too: the routed destination when there is a route, a clear when
 * there is not. A SET sent now also retires a clear queued earlier this tick
 * (the old route's abandonment): the clear goes out at tick end, after this
 * SET, and would take the new flag down with the old one.
 */
static void
map_flag_send_dest(
    struct ToriRSServerPlayer* player,
    int base_x,
    int base_z)
{
    if( base_x >= 0 && player->waypoint_index >= 0 && player->dest_x >= 0 )
    {
        ToriRSServer_SendSetMapFlag(player, player->dest_x - base_x, player->dest_z - base_z);
        player->clear_map_flag = 0;
    }
    else
        player->clear_map_flag = 1;
}

/*
 * A move click this server refused (locked, stunned) still put a flag up on
 * the client: put the client's flag back to the route the player is really
 * on, or take it down.
 */
static void
map_flag_restate_refused_move(
    struct ToriRSServerPlayer* player,
    int name)
{
    if( name == PKTOUT_NAME_MOVE_GAMECLICK || name == PKTOUT_NAME_MOVE_MINIMAPCLICK ||
        name == PKTOUT_NAME_MOVE_OPCLICK )
        map_flag_send_dest(player, ToriRSServer_SceneBaseX(), ToriRSServer_SceneBaseZ());
}

/*
 * Fill waypoints from a BFS to (x, z). Used for ground clicks and as the body
 * of walk_to_approach when the approach is EXACT.
 */
static int
waypoints_walk_to(
    struct ToriRSServerPlayer* player,
    int x,
    int z)
{
    int path_x[TORIRSSERVER_STEP_MAX];
    int path_z[TORIRSSERVER_STEP_MAX];
    int steps = ToriRSServer_SceneRoute(player->level, player->x, player->z, x, z, path_x, path_z,
                                    TORIRSSERVER_STEP_MAX);

    if( steps < 0 )
    {
        /*
         * Route failed, so do not move.
         *
         * The reference has no straight-line fallback: an unreachable click is
         * a click that does nothing. Leaving the waypoint queue empty is the
         * correct answer.
         */
        player->waypoint_index = -1;
        player->dest_x = -1;
        player->dest_z = -1;
        return 0;
    }
    queue_path_as_waypoints(player, path_x, path_z, steps);

    /* collision_map_route_tiles returns walk order, so its final tile is the
     * actual arrival.  That differs from (x,z) when the official move-near
     * fallback answers an unreachable ground click, such as Inferno lava.
     * Keeping the raw click here discarded the result of Statics.method5592:
     * movement used the nearest path, but destination state and SET_MAP_FLAG
     * still named the blocked tile. */
    if( steps > 0 )
    {
        player->dest_x = path_x[steps - 1];
        player->dest_z = path_z[steps - 1];
    }
    else
    {
        player->dest_x = player->x;
        player->dest_z = player->z;
    }
    return 1;
}

static void
waypoints_walk_to_approach(
    struct ToriRSServerPlayer* player,
    int x,
    int z,
    struct CollisionApproach const* approach)
{
    int path_x[TORIRSSERVER_STEP_MAX];
    int path_z[TORIRSSERVER_STEP_MAX];
    int arrive_x = x;
    int arrive_z = z;
    int steps;

    assert(approach);
    steps = ToriRSServer_SceneRouteOp(player->level, player->x, player->z, x, z, approach, path_x,
                                   path_z, TORIRSSERVER_STEP_MAX, &arrive_x, &arrive_z);
    if( steps < 0 )
    {
        player->waypoint_index = -1;
        return;
    }
    queue_path_as_waypoints(player, path_x, path_z, steps);
    player->dest_x = arrive_x;
    player->dest_z = arrive_z;
}

/*
 * The deck tile a rider can get CLOSEST to an off-deck point: the point
 * inverse-projected into deck space and clamped to the hull rectangle (the
 * centred planking bound the gunwale enforces). This is the deck-space twin
 * of the root's own "click an unreachable tile, walk as near as the flood
 * gets" behaviour: click past the rail, run to the rail.
 */
static void
vessel_closest_deck_tile(
    const struct ToriRSServerVessel* vessel,
    int root_tile_x,
    int root_tile_z,
    int* out_x,
    int* out_z)
{
    int base_x = 0;
    int base_z = 0;
    int zones_x = 0;
    int zones_z = 0;
    int deck_fx;
    int deck_fz;
    int tx;
    int tz;
    int min_x;
    int min_z;

    assert(vessel);
    assert(out_x);
    assert(out_z);
    ToriRSServer_MapInstanceBase(vessel->instance, &base_x, &base_z);
    ToriRSServer_VesselDeckZones(vessel, &zones_x, &zones_z);
    ToriRSServer_VesselRootToDeck(
        vessel, root_tile_x * 128 + 64, root_tile_z * 128 + 64, &deck_fx, &deck_fz);
    tx = base_x + (deck_fx >> 7);
    tz = base_z + (deck_fz >> 7);
    min_x = base_x + (zones_x * 8 - vessel->size_x_tiles) / 2;
    min_z = base_z + (zones_z * 8 - vessel->size_z_tiles) / 2;
    if( tx < min_x )
        tx = min_x;
    if( tx > min_x + vessel->size_x_tiles - 1 )
        tx = min_x + vessel->size_x_tiles - 1;
    if( tz < min_z )
        tz = min_z;
    if( tz > min_z + vessel->size_z_tiles - 1 )
        tz = min_z + vessel->size_z_tiles - 1;
    *out_x = tx;
    *out_z = tz;
}

void
ToriRSServer_WorldWalkTo(
    struct ToriRSServer* srv,
    int x,
    int z)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int base_x;
    int base_z;

    steps_clear(player);
    player->dest_x = x;
    player->dest_z = z;
    player->steps_taken = 0;
    if( !waypoints_walk_to(player, x, z) )
    {
        /* The client already put a flag on the click; a click that goes
         * nowhere has to take it down (map_flag_send_dest). */
        player->clear_map_flag = 1;
        return;
    }

    /* Server owns the yellow cross: scene-local routed destination.  For an
     * unreachable click this is the move-near arrival, not the raw click. */
    base_x = ToriRSServer_SceneBaseX();
    base_z = ToriRSServer_SceneBaseZ();
    map_flag_send_dest(player, base_x, base_z);
}

void
ToriRSServer_WorldWalkToApproach(
    struct ToriRSServer* srv,
    int x,
    int z,
    struct CollisionApproach const* approach)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int base_x;
    int base_z;

    assert(approach);
    /* A rider aimed at an OFF-DECK target cannot flood toward it — the
     * gunwale is absolute and pool coordinates and root tiles are two
     * unrelated spaces. What they CAN do is close the distance the deck
     * allows: walk to the deck tile whose projection is nearest the target
     * (click a shore npc — run to the rail), and let the per-tick reach
     * judgment (interaction_try, from the projected tile) decide whether
     * the swing lands from there. Every op handler funnels its approach
     * walk through here, so this is the one seam. */
    {
        int reach_x;
        int reach_z;

        ToriRSServer_PlayerReachTile(srv, player, x, z, &reach_x, &reach_z);
        if( reach_x != player->x || reach_z != player->z )
        {
            struct ToriRSServerVessel* deck =
                ToriRSServer_VesselAtTile(srv, player->x, player->z);
            int rail_x;
            int rail_z;

            if( !deck )
                return;
            vessel_closest_deck_tile(deck, x, z, &rail_x, &rail_z);
            if( srv->verbose )
                fprintf(stderr,
                        "torirsserver: rail-approach target=%d,%d rail=%d,%d player=%d,%d\n",
                        x, z, rail_x, rail_z, player->x, player->z);
            if( rail_x != player->x || rail_z != player->z )
                ToriRSServer_WorldWalkTo(srv, rail_x, rail_z);
            return;
        }
    }
    steps_clear(player);
    player->dest_x = x;
    player->dest_z = z;
    player->steps_taken = 0;
    waypoints_walk_to_approach(player, x, z, approach);

    base_x = ToriRSServer_SceneBaseX();
    base_z = ToriRSServer_SceneBaseZ();
    if( base_x >= 0 && player->waypoint_index >= 0 )
        map_flag_send_dest(player, base_x, base_z);
}

/* ------------------------------------------------------------------ */
/* Interactions                                                        */
/* ------------------------------------------------------------------ */

/*
 * Chebyshev distance from a point to a rectangle, 0 when inside.
 *
 * Rectangle rather than point because targets have footprints: a 3x3 npc is
 * "next to you" from a tile that is three away from its south-west corner, and
 * testing against the corner alone makes large npcs unreachable from two of
 * their four sides.
 */
int
distance_to_rect(
    int from_x,
    int from_z,
    int rect_x,
    int rect_z,
    int size_x,
    int size_z)
{
    int dx = 0;
    int dz = 0;

    if( from_x < rect_x )
        dx = rect_x - from_x;
    else if( from_x > rect_x + size_x - 1 )
        dx = from_x - (rect_x + size_x - 1);
    if( from_z < rect_z )
        dz = rect_z - from_z;
    else if( from_z > rect_z + size_z - 1 )
        dz = from_z - (rect_z + size_z - 1);

    return dx > dz ? dx : dz;
}

void
ToriRSServer_WorldInteractionClearAt(struct ToriRSServerPlayer* player)
{
    assert(player);
    memset(&player->interaction, 0, sizeof(player->interaction));
    player->interaction.kind = TORIRSSERVER_INTERACT_NONE;
    player->interaction.npc_slot = -1;
    player->interaction.ap_range = TORIRSSERVER_AP_RANGE_DEFAULT;
    player->interaction_serial++;
}

void
ToriRSServer_WorldInteractionClear(struct ToriRSServer* srv)
{
    ToriRSServer_WorldInteractionClearAt(srv->active_player);
}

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
    int size_z)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct ToriRSServerInteraction* interaction = &player->interaction;
    int sx = size_x > 0 ? size_x : 1;
    int sz = size_z > 0 ? size_z : 1;

    player->interaction_serial++;
    interaction->kind = kind;
    interaction->op = op;
    interaction->npc_slot = npc_slot;
    interaction->target_id = target_id;
    interaction->target_generation = 0;
    if( kind == TORIRSSERVER_INTERACT_NPC && npc_slot >= 0 && npc_slot < TORIRSSERVER_NPC_MAX )
        interaction->target_generation = srv->npcs[npc_slot].generation;
    else if( kind == TORIRSSERVER_INTERACT_PLAYER && npc_slot >= 0 &&
             npc_slot < srv->player_count )
        interaction->target_generation = srv->players[npc_slot].login_generation;
    else if( kind == TORIRSSERVER_INTERACT_OBJ )
    {
        for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
        {
            const struct ToriRSServerGroundObj* obj = &srv->ground[i];

            if( ToriRSServer_WorldGroundVisibleTo(srv, i, srv->active_player->pid) &&
                obj->obj_id == target_id && obj->x == tile_x &&
                obj->z == tile_z && obj->level == level )
            {
                interaction->target_generation = (uint32_t)obj->generation;
                break;
            }
        }
    }
    interaction->x = tile_x;
    interaction->z = tile_z;
    interaction->level = level;
    interaction->size_x = sx;
    interaction->size_z = sz;
    interaction->ap_tried = 0;
    /* A client's latch until a script says otherwise (p_opnpc). */
    interaction->scripted = 0;
    /* `PathingEntity.setInteraction` resets both, and it has to: an ap range a
     * previous interaction narrowed would otherwise decide how close this one
     * has to get. */
    interaction->ap_range = TORIRSSERVER_AP_RANGE_DEFAULT;
    interaction->ap_range_called = 0;
    /* Cleared here for the same reason `ap_tried` is: this call establishes a
     * *new* interaction, and the two form flags select which trigger family it
     * resolves to. Both callers that want a form set it immediately after this
     * returns, so clearing costs them nothing — and an op interaction that
     * inherited a previous cast's `spell` would run `[apnpct]` for a click. */
    interaction->use_on = 0;
    interaction->spell = 0;

    /* LostCity PathingEntity.setInteraction: only NonPathingEntity (loc/obj)
     * records targetX/Z for reorient() to consume after movement. Pathing
     * targets use FACE_ENTITY; leave any prior face_target stash alone. */
    if( kind == TORIRSSERVER_INTERACT_LOC || kind == TORIRSSERVER_INTERACT_OBJ )
    {
        player->face_target_x = ToriRSServer_CoordFine(tile_x, sx);
        player->face_target_z = ToriRSServer_CoordFine(tile_z, sz);
        player->face_target_size_x = sx;
        player->face_target_size_z = sz;
    }
    /* The walk to a new target never resets a held face: its own face takes
     * over (player_face_hold). */
    player->face_hold_superseded = 1;
}

/**
 * The loc an interaction is about, by id first and position second.
 *
 * A tile routinely carries more than one loc — 3226,3223 in Lumbridge holds the
 * castle door *and* a wall decoration — so "whatever is at this tile" is not a
 * safe way to re-find one. The id is tried first; only when it is gone does the
 * tile-only form apply, which is the case that matters for a door somebody else
 * opened while the player was walking over. That door is still the thing they
 * clicked, and its id having changed is not staleness.
 */
/*
 * Bind a built window that CONTAINS the tile when the bound one does not —
 * the dual-frame rule for loc lookups. An aboard player's own window is
 * deliberately anchored under the hull (player_scene_anchor), so a click on
 * a DECK loc arrives with a binding that cannot see it: the loc lives in the
 * vessel's pinned deck window. Every slot a find returns is an index into
 * the BOUND window's arrays, so the binding must move before the find and
 * stay for the operation that consumes the slot; the per-phase
 * ToriRSServer_WorldSetActive restores the player's own binding afterwards.
 */
static void
scene_bind_covering(
    int tile_x,
    int tile_z)
{
    if( ToriRSServer_SceneWindowContains(ToriRSServer_SceneBoundWindow(), tile_x, tile_z) )
        return;
    for( int i = 0; i < ToriRSServer_SceneWindowTop(); i++ )
    {
        struct ToriRSServerSceneWindow* window = ToriRSServer_SceneWindowPeek(i);

        if( !window || !ToriRSServer_SceneWindowBuilt(window) ||
            !ToriRSServer_SceneWindowContains(window, tile_x, tile_z) )
            continue;
        ToriRSServer_SceneBindWindow(window);
        return;
    }
}

static int
find_interaction_loc(
    int tile_x,
    int tile_z,
    int level,
    int loc_id)
{
    int slot;

    scene_bind_covering(tile_x, tile_z);
    slot = ToriRSServer_SceneFindLoc(tile_x, tile_z, level, loc_id);
    if( slot >= 0 )
        return slot;
    return ToriRSServer_SceneFindLoc(tile_x, tile_z, level, -1);
}

/**
 * Is the target still there, and where?
 *
 * Returns 0 when the interaction is stale, which is the common case rather than
 * the exotic one: npcs die and respawn into the same slot, doors are opened by
 * something else, and a ground obj is taken by whoever got there first. An npc
 * is re-read every tick because it *moves* — walking to where it was is not the
 * same as walking to where it is.
 */
static int
interaction_target(
    struct ToriRSServer* srv,
    int* out_x,
    int* out_z,
    int* out_size_x,
    int* out_size_z)
{
    struct ToriRSServerInteraction* interaction = &srv->active_player->interaction;

    switch( interaction->kind )
    {
    case TORIRSSERVER_INTERACT_NPC:
    {
        struct ToriRSServerNpc* npc;

        if( interaction->npc_slot < 0 || interaction->npc_slot >= TORIRSSERVER_NPC_MAX )
            return 0;
        npc = &srv->npcs[interaction->npc_slot];
        /*
         * Slot reuse: same index, a different npc. Acting on it would attack
         * whatever respawned there — and `generation` is the whole of that
         * test. Every spawn into a slot bumps it (`ToriRSServer_WorldNpcSpawn`),
         * so (slot, generation) names one npc for its entire life, which is
         * exactly what the reference gets for free by holding the object.
         *
         * The TYPE deliberately takes no part, and this is a considered
         * divergence: `Player.validateTarget` compares `targetSubject.type`
         * against `target.type` with the comment "this is effectively checking
         * if the Npc or Loc did a changetype", so upstream a transformation
         * ends the interaction. Here it must not. `npc_changetype` is the same
         * npc in a new form — Verzik between phases, Xarpus between his
         * feeding and combat types — and losing the interaction loses the
         * fight: the interaction is cleared, and with it the `p_opnpc(2)`
         * re-issue at the end of `[label,player_melee_attack]` that is the
         * only thing re-arming the swing. The player stands there, still
         * walking after a boss that no longer takes hits.
         *
         * So the live type is ADOPTED rather than compared. Everything
         * downstream keys off `target_id` — `interaction_category`, the ap
         * rung, the `[opnpc<n>]` dispatch — and adopting it is what makes them
         * resolve against what the npc is NOW, which is the reference's own
         * `NpcType.get(target.type)` read at dispatch time. A phase that binds
         * its own `[apnpc2,<new type>]` therefore gets it on the next swing.
         *
         * The footprint travels with it, and only with it. A transform that
         * grows the npc has already moved its collision rectangle
         * (`npc_changetype_rehydrate` releases and retakes the occupancy), and
         * an approach still measuring the 3x3 of Xarpus' feeding form would
         * walk the player under the 5x5 he is now. But the refresh is gated on
         * the type having actually changed rather than run every tick,
         * because the interaction's footprint is its opener's to state: the
         * under-a-size-5-npc stanza below stands a 1x1 goblin in for a boss by
         * describing it as 5x5 in the interaction, and a size re-read on every
         * tick quietly puts that back to 1 and tests nothing.
         */
        if( !npc->active || npc->generation != interaction->target_generation )
            return 0;
        /* The REACH level, not the raw one: a rider's own level is a deck
         * plane (planking at plane 1), and comparing it against a shore
         * npc's root level silently ended every attack from the boat as "the
         * target is gone" — no walk, no cannot-reach, nothing. */
        if( npc->level !=
            ToriRSServer_PlayerReachLevel(srv, srv->active_player, npc->x, npc->z) )
            return 0;
        if( npc->death_tick >= 0 )
            return 0;
        if( npc->type != interaction->target_id )
        {
            int size = npc->size > 0 ? npc->size : 1;

            interaction->target_id = npc->type;
            interaction->size_x = size;
            interaction->size_z = size;
        }
        *out_x = npc->x;
        *out_z = npc->z;
        *out_size_x = interaction->size_x;
        *out_size_z = interaction->size_z;
        return 1;
    }

    case TORIRSSERVER_INTERACT_PLAYER:
    {
        struct ToriRSServerPlayer* target;

        if( interaction->npc_slot < 0 || interaction->npc_slot >= srv->player_count )
            return 0;
        target = &srv->players[interaction->npc_slot];
        /* Logged out or on its way out (the reference's isValid), or the
         * slot now holds somebody else. */
        if( !ToriRSServer_PlayerIsValid(target) || target->pid != interaction->target_id ||
            target->login_generation != interaction->target_generation )
            return 0;
        if( target == srv->active_player )
            return 0;
        if( target->level !=
            ToriRSServer_PlayerReachLevel(srv, srv->active_player, target->x, target->z) )
            return 0;
        *out_x = target->x;
        *out_z = target->z;
        *out_size_x = 1;
        *out_size_z = 1;
        return 1;
    }

    case TORIRSSERVER_INTERACT_LOC:
    {
        int slot = find_interaction_loc(interaction->x, interaction->z, interaction->level,
                                        interaction->target_id);
        struct ToriRSServerSceneLoc* loc = ToriRSServer_SceneLoc(slot);

        /* A tile with nothing on it at all is genuinely stale. */
        if( !loc )
            return 0;
        *out_x = loc->x;
        *out_z = loc->z;
        *out_size_x = loc->size_x > 0 ? loc->size_x : 1;
        *out_size_z = loc->size_z > 0 ? loc->size_z : 1;
        return 1;
    }

    case TORIRSSERVER_INTERACT_OBJ:
        for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
        {
            struct ToriRSServerGroundObj* obj = &srv->ground[i];

            if( !ToriRSServer_WorldGroundVisibleTo(srv, i, srv->active_player->pid) ||
                obj->obj_id != interaction->target_id )
                continue;
            if( obj->x != interaction->x || obj->z != interaction->z )
                continue;
            if( obj->level != interaction->level )
                continue;
            if( (uint32_t)obj->generation != interaction->target_generation )
                continue;
            *out_x = obj->x;
            *out_z = obj->z;
            *out_size_x = 1;
            *out_size_z = 1;
            return 1;
        }
        return 0;

    case TORIRSSERVER_INTERACT_NONE:
    default:
        return 0;
    }
}

/*
 * The category rung of the trigger lookup, per subject kind.
 *
 * `Player.getOpTrigger` passes `type.category` for npc, loc and obj alike, and
 * all three answer here as of 2026-08-02:
 *
 * - **obj** — config opcode 94, a number the cache states and
 *   `pack/<rev>/category.pack` names. This is the rung `[opheld1,_bones]` binds
 *   through.
 * - **npc** — config opcode 18, the same arrangement one namespace over. The
 *   comment that used to sit here said an osrs239 npc record "carries no
 *   category at all… absent, which is why `struct ToriRSServerNpcInfo` has no field
 *   for it". That was wrong, and wrong in the direction that costs the most:
 *   the cache states a category on **9,149 of its 16,292 npc records**, the
 *   decoder has read it into `RSCache_Dat2ConfigNpc.category` all along, and
 *   `cachepack` round-trips it. It was unread, not absent. Names for the ids
 *   come from the crawl in `pack/<rev>/category.pack` (triage §7.6b, §9 step 3b).
 * - **loc** — config opcode 61, and this arm returned a hardcoded -1 until
 *   2026-08-02 for a reason that had two halves. The first was real: the linked
 *   decoder read opcode 61 and threw the value away, so no loc in this tree had a
 *   category to pass. The second was that `ToriRSServerLocDef.category` existed and
 *   was a *private two-valued door enum* whose values (1 and 2) would have
 *   aliased onto real ids in `pack/<rev>/category.pack` — passing it would have bound
 *   every door in the game to `weapon_staff`'s scripts, quietly. Both are gone:
 *   `dat2_config_loc.c` keeps the field, the def's is a pack id, and
 *   `ToriRSServer_LocCategory` merges the two in that order.
 */
int
interaction_category(const struct ToriRSServerInteraction* interaction)
{
    switch( interaction->kind )
    {
    case TORIRSSERVER_INTERACT_OBJ:
    {
        const struct ToriRSServerObjInfo* info = ToriRSServer_ObjInfo(interaction->target_id);

        return info->category > 0 ? info->category : -1;
    }
    case TORIRSSERVER_INTERACT_NPC:
        return ToriRSServer_NpcCategory(interaction->target_id);
    case TORIRSSERVER_INTERACT_LOC:
        return ToriRSServer_LocCategory(interaction->target_id);
    default:
        return -1;
    }
}

/**
 * One loc trigger lookup: the varbit-resolved CHILD first, the BASE multiloc
 * wrapper second.
 *
 * `Player.getOpTrigger` looks a multiloc up on the resolved child and stops
 * there, and for the reference's own scripts that is enough because they bind
 * the child. This content pack binds the WRAPPER: 420 loc triggers on 381
 * distinct multiloc bases, of which 274 have no child binding anywhere
 * (`[oplocu,golem_statuettea]` in quest_golem/scripts/golem_portal.rs2:67,
 * `[oploc1,dt2_digsite_crevice]`, the Fremennik Isles rope bridges, Beneath
 * Cursed Sands' plaques and urns). The wrapper is the id an author reads off
 * `configs/osrs243/all.loc`; the children are generated art states, and the state test
 * the child id would have encoded is written inside the script instead.
 *
 * With the child lookup alone every one of those bindings is dead code, and the
 * miss is invisible: the dispatch answers `[proc,nothing_interesting_message]`,
 * the same sentence content's own `^dm_default` prints, so from a quest file a
 * trigger that was never found reads exactly like a script that ran and refused.
 * The Golem's statuette alcove is that case — the press is correct on both ends
 * (`<- OPLOCU loc=6303 at 2718,4899 use=4618`, 6303=golem_statuettea,
 * 4618=golem_statuette) and the engine's own verbose line says `no trigger for
 * [oplocu,golem_statuette_facing_right]` while the binding sits on
 * `golem_statuettea`.
 *
 * Child FIRST, so nothing that passes today moves: `[oploc1,ernest_doorajar]`
 * and every other child-bound script still wins its own lookup, and the base
 * rung is reached only where the child lookup found nothing at all. A DECLINE
 * counts as nothing found here for the same reason it does inside
 * `run_trigger_impl`'s own ladder — a script that says "not mine" must not
 * consume the interaction the wrapper's script was written to answer.
 *
 * Deliberately NOT applied twice over:
 *  - `[locstep]` (player_process_locstep) — all ten bindings in the pack name
 *    base and child explicitly, so a base rung would double-fire.
 *  - the op-table validation in `handle_oploc` and `p_oploc`. The CLIENT
 *    resolves the same transform and builds the menu off the CHILD's record
 *    (world_scenery.u.c `world_builder_resolve_loc_for_place` feeding
 *    `World_SceneryRegister` the resolved `config_loc->actions`), so validating
 *    against the child is validating against exactly what the player was
 *    offered. Accepting the base's op there would admit clicks no client can
 *    produce and give up the desync guard for nothing. A wrapper whose child
 *    declares no op at all is not reachable from either end — that is a content
 *    decision (`dt2_digsite_crevice_blocked_noop`), not this seam.
 */
static int
run_loc_trigger_with_base(
    struct ToriRSServer* srv,
    int trigger,
    int child_type,
    int child_category,
    int base_type,
    int loc_slot)
{
    int ran;

    assert(srv);

    ran = ToriRSServer_ScriptsRunTriggerOnLoc(srv, trigger, child_type, child_category, loc_slot);
    if( ran != TORIRSSERVER_TRIGGER_NONE || base_type == child_type )
        return ran;
    return ToriRSServer_ScriptsRunTriggerOnLoc(srv, trigger, base_type,
                                               ToriRSServer_LocCategory(base_type), loc_slot);
}

/**
 * Fire one trigger for this interaction, with whatever entity it is *about*
 * bound as the script's active one.
 *
 * The npc has ridden along since the family was written; the loc had not, and
 * that omission is what the `oploc` fallback row was really waiting on — see
 * `ToriRSServer_ScriptsRunTriggerOnLoc`. Stated in one function because the ap
 * rung and the op dispatch both need it and a second copy is how the two come to
 * disagree about a script's execution context.
 *
 * `find_interaction_loc` rather than the interaction's own slot, for the reason
 * that function's own comment gives: between the click and the dispatch the loc
 * can have been changed by somebody else, and that door is still the thing the
 * player clicked.
 */
/*
 * An item used on another player: keyed by the ITEM (there is no player type to
 * key on, and the reference names `[applayeru,rotten_tomato]` after the thrown
 * obj), with the player clicked bound as the script's secondary player. The
 * item is the one `useon_interact` latched; the walk has not touched it.
 */
static int
run_player_useon_trigger(
    struct ToriRSServer* srv,
    const struct ToriRSServerInteraction* interaction,
    int trigger)
{
    int use_obj = srv->active_player->last_useitem;
    const struct ToriRSServerObjInfo* info = ToriRSServer_ObjInfo(use_obj);

    assert(interaction->kind == TORIRSSERVER_INTERACT_PLAYER);
    assert(interaction->use_on);
    return ToriRSServer_ScriptsRunPlayerTrigger(srv, trigger, use_obj,
                                                info->category > 0 ? info->category : -1,
                                                interaction->npc_slot);
}

static int
run_interaction_trigger(
    struct ToriRSServer* srv,
    const struct ToriRSServerInteraction* interaction,
    int trigger)
{
    /*
     * A cast is keyed by the spell, not by what it is aimed at — the reference
     * writes one `[apnpct,magic_spellbook:wind_strike]` per spell and matches no
     * npc — and its subject is a *component uid*, which does not fit the
     * compiled lookup key. So it needs its own dispatcher, and it needs it for
     * every target kind including LOC, whose by-name rung is about the loc.
     * See ToriRSServer_ScriptsRunSpellTrigger.
     *
     * The target is still bound as the script's ACTIVE entity, exactly as the
     * op arms below bind theirs. Being keyed by the spell decides which script
     * runs; it does not decide what that script can see. Without this an
     * `[aploct,<component>]` ran with no active loc and its first `loc_coord`
     * aborted with "the active loc is gone" — the same defect the `[oploc<n>]`
     * family had, in the one family that had no reason to be exempt. A familiar
     * special cast at a tree is exactly that shape: the script's whole subject
     * is the loc it was aimed at.
     */
    if( interaction->spell )
    {
        int loc_slot = -1;
        int result;

        if( interaction->kind == TORIRSSERVER_INTERACT_LOC )
        {
            loc_slot = find_interaction_loc(interaction->x, interaction->z, interaction->level,
                                            interaction->target_id);
        }
        else if( interaction->kind == TORIRSSERVER_INTERACT_OBJ )
        {
            int obj_slot = ToriRSServer_WorldGroundFind(srv, srv->active_player, interaction->x,
                                                     interaction->z, interaction->level,
                                                     interaction->target_id);

            srv->pending_active_obj =
                obj_slot >= 0 ? ToriRSServer_WorldObjHandle(srv, obj_slot) : 0;
        }
        result = ToriRSServer_ScriptsRunSpellTrigger(
            srv, trigger, interaction->spell,
            interaction->kind == TORIRSSERVER_INTERACT_NPC ? interaction->npc_slot : -1,
            interaction->kind == TORIRSSERVER_INTERACT_PLAYER ? interaction->npc_slot : -1, loc_slot);
        srv->pending_active_obj = 0;
        return result;
    }

    if( interaction->kind == TORIRSSERVER_INTERACT_PLAYER && interaction->use_on )
        return run_player_useon_trigger(srv, interaction, trigger);

    if( interaction->kind == TORIRSSERVER_INTERACT_LOC )
    {
        int slot = find_interaction_loc(interaction->x, interaction->z, interaction->level,
                                        interaction->target_id);
        int type = ToriRSServer_LocResolveTransform(srv->active_player, interaction->target_id);
        int category;

        if( type < 0 )
            type = interaction->target_id;
        category = ToriRSServer_LocCategory(type);
        /* The ap rung takes the same child-then-base ladder as the op arms, so
         * the two cannot disagree about which script owns a wrapper. Inert on
         * today's pack — not one of the 30 `[aploc*]` bindings names a multiloc
         * base — and that is the point: the `[oplocu]` family stayed broken for
         * months precisely because one arm of this family was written
         * differently from the others. */
        return run_loc_trigger_with_base(srv, trigger, type, category, interaction->target_id,
                                         slot);
    }
    {
        int category = interaction_category(interaction);

        return ToriRSServer_ScriptsRunTrigger(srv, trigger, interaction->target_id, category,
                                           interaction->npc_slot);
    }
}

/**
 * The `[ap*]` trigger this interaction resolves to. Its `[op*]` twin is +7.
 *
 * +7 is not a coincidence and not a table: `ss_trigger.h` lays every family out
 * as `ap1..ap5, apU, apT, op1..op5, opU, opT`, so `APLOC1 59 -> OPLOC1 66` and
 * `APLOCU 64 -> OPLOCU 71` are the same offset. The reference stores the ap id
 * and adds 7 (`Player.getOpTrigger`), which is why it is stated once here.
 *
 * A use-on carries no op number — "use this on that" is one verb — so the `u`
 * form ignores `op` entirely. Separated into a function rather than grown inside
 * `ToriRSServer_WorldProcessInteraction` because that function holds three of the
 * seven `enum ToriRSServerFallback` call sites, and Phase 3 has to be able to delete
 * them out of arms nothing else has rewritten.
 */
static int
interaction_ap_trigger(
    enum ToriRSServerInteractionKind kind,
    int op,
    int use_on,
    int spell)
{
    /* The `t` form outranks the `u` form because nothing sets both: a cast is
     * started by `p_opnpct` and a use-on by the use-on handler, and neither
     * clears the other's field on an interaction it did not create. Testing
     * `spell` first means a leftover `use_on` cannot steer a cast. */
    switch( kind )
    {
    case TORIRSSERVER_INTERACT_NPC:
        if( spell )
            return SS_TRIGGER_APNPCT;
        return use_on ? SS_TRIGGER_APNPCU : SS_TRIGGER_APNPC1 + (op - 1);
    case TORIRSSERVER_INTERACT_LOC:
        if( spell )
            return SS_TRIGGER_APLOCT;
        return use_on ? SS_TRIGGER_APLOCU : SS_TRIGGER_APLOC1 + (op - 1);
    case TORIRSSERVER_INTERACT_OBJ:
        if( spell )
            return SS_TRIGGER_APOBJT;
        return use_on ? SS_TRIGGER_APOBJU : SS_TRIGGER_APOBJ1 + (op - 1);
    case TORIRSSERVER_INTERACT_PLAYER:
        if( spell )
            return SS_TRIGGER_APPLAYERT;
        return use_on ? SS_TRIGGER_APPLAYERU : SS_TRIGGER_APPLAYER1 + (op - 1);
    default:
        return -1;
    }
}

/* The engine's own behaviour for an op nothing was bound to. Defined below;
 * these are what used to run inline inside the packet handlers. */
static void
interaction_engine_npc(
    struct ToriRSServer* srv,
    int slot,
    int op_num);

/* ------------------------------------------------------------------ */
/* The verbs the engine answers itself                                 */
/* ------------------------------------------------------------------ */

/*
 * The cache menu verbs this engine implements, named once.
 *
 * Each of these is read off the record's own op list rather than an id list:
 * OldSchool has dozens of npcs that say "Attack" and a list would be a second
 * copy kept by hand and wrong for whichever one nobody added.
 *
 * **The loc verbs left on 2026-08-02** — "Bank", "Use-quickly", "Climb-up",
 * "Climb-down" and a bare "Climb" — with `interaction_engine_loc`, the row that
 * declared it and everything the row reached. The argument above is why a *list*
 * was wrong and it stays true; what changed is that the answer is no longer to
 * read the verb in C at all. A script cannot read a menu verb, so the grouping
 * moved to content as data derived from the cache and checked against it:
 * `tools/bank_import.py` writes the 78 records that say "Bank" as name bindings,
 * `tools/ladder_import.py` writes the 1,445 that say a climb verb as four
 * allocated categories plus 17 names. "Use-quickly" matched zero records in this
 * cache and moved nowhere.
 *
 * They are gathered here because a *second* reader needs them —
 * `ToriRSServer_ScriptsReportShadowedOps`, which asks at load which of these
 * verbs content has bound a trigger over. Two copies of the list is two
 * chances for the report to say the opposite of what the runtime does, and a
 * report that disagrees with the behaviour it describes is worse than none.
 *
 * That these are string literals in C is the standing violation
 * PORTING_GUIDE §2.4 item 2 names, and it is not fixed here: the verb is the
 * cache's own word and the comparison is how the engine reads it. What is
 * fixed is that there is now one occurrence of each instead of seven.
 */
#define TORIRSSERVER_VERB_ATTACK "Attack"
static const char* const k_engine_npc_verbs[] = { TORIRSSERVER_VERB_ATTACK };

static const char*
claimed_in(
    const char* verb,
    const char* const* claimed,
    size_t count)
{
    assert(verb);
    for( size_t i = 0; i < count; i++ )
        if( strcmp(verb, claimed[i]) == 0 )
            return claimed[i];
    return NULL;
}

const char*
ToriRSServer_WorldEngineClaimedVerb(
    int trigger,
    int32_t subject)
{
    if( trigger >= SS_TRIGGER_OPNPC1 && trigger <= SS_TRIGGER_OPNPC5 )
    {
        const struct ToriRSServerNpcInfo* info = ToriRSServer_NpcInfo((int)subject);
        int op_num = trigger - SS_TRIGGER_OPNPC1 + 1;

        if( !info || !info->ops[op_num - 1] )
            return NULL;
        return claimed_in(info->ops[op_num - 1], k_engine_npc_verbs,
                          sizeof(k_engine_npc_verbs) / sizeof(k_engine_npc_verbs[0]));
    }
    /*
     * `[oploc<n>]`, `[opheld<n>]` and `[opobj<n>]` were all here and none is now.
     * With `interaction_engine_loc`, the held tail of `handle_opheld` and
     * `interaction_engine_obj` gone, the engine answers no loc, held or ground
     * verb at all — so there is nothing for a door, a ladder, a bank booth, a
     * wielded weapon or a pile on the floor to shadow, and the report correctly
     * says nothing about them. Their verb macros went in the same commits:
     * leaving them would make a later `[oploc2,<loc>]` or `[opheld2,<obj>]`
     * report as shadowing a verb nothing answers, which is worse than silence.
     */
    return NULL;
}

/*
 * Approach geometry for the latched interaction — same shape the walk used, so
 * reach and route cannot disagree.
 */
static void
interaction_build_approach(
    struct ToriRSServer* srv,
    int size_x,
    struct CollisionApproach* approach)
{
    struct ToriRSServerInteraction const* interaction = &srv->active_player->interaction;

    assert(approach);
    if( interaction->kind == TORIRSSERVER_INTERACT_LOC )
    {
        int loc_slot = find_interaction_loc(interaction->x, interaction->z, interaction->level,
                                            interaction->target_id);
        ToriRSServer_SceneLocApproach(loc_slot, approach);
    }
    else if( interaction->kind == TORIRSSERVER_INTERACT_NPC )
        ToriRSServer_SceneNpcApproach(size_x, approach);
    else if( interaction->kind == TORIRSSERVER_INTERACT_PLAYER )
        ToriRSServer_SceneNpcApproach(1, approach);
    else
        ToriRSServer_SceneObjApproach(0, approach);
}

/*
 * LostCity PathingEntity.randomWalk — one cardinal step off a stacked target.
 * Deterministic via the player's own stream (selftests need a stable chase).
 *
 * The reference guards this branch with `moveStrategy === NAIVE`, so it is what
 * an *npc* does when it ends up under its target; rsmod spells the same thing
 * out as `NpcInteractionProcessor.stepAwayFromTarget`. Running it for the
 * player is the pre-`under_target_routes_out` behaviour and is kept only for
 * eras that state it — see interaction_path_to_pathing_target.
 */
static void
interaction_random_walk(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int x = player->x;
    int z = player->z;

    struct ToriRSServerRandomStream* random = ToriRSServer_WorldPlayerRandom(player);

    if( random_range(random, 0, 1) == 0 )
        x += random_range(random, 0, 1) == 0 ? -1 : 1;
    else
        z += random_range(random, 0, 1) == 0 ? -1 : 1;
    player->waypoints[0].x = (int16_t)x;
    player->waypoints[0].z = (int16_t)z;
    player->waypoint_index = 0;
    player->dest_x = x;
    player->dest_z = z;
}

/*
 * Where the interacting player stands FOR REACH PURPOSES (SAILING: attacking
 * off the gunwale). A rider's feet are deck-instance pool tiles, hundreds of
 * squares from any shore target — but the launch model lets them fish, shoot
 * and cast over the side, and every range/LoS/adjacency judgment against an
 * OFF-DECK target must therefore use the PROJECTED position: the deck tile
 * pushed through the hull into the root world, the same tile the shore
 * already sees them at (obs_*). A target on the SAME deck keeps the raw
 * coordinates — two things on one deck measure in deck space, where their
 * collision and routing actually live. Returns 1 when the projection was
 * applied (target off this player's deck), 0 for the everyday case.
 */
static int
interaction_reach_position(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int target_x,
    int target_z,
    int* out_x,
    int* out_z)
{
    ToriRSServer_PlayerReachTile(srv, player, target_x, target_z, out_x, out_z);
    /* Pool tiles and root tiles never coincide (the reservation band is off
     * the map), so "the projection was applied" reads directly. */
    return *out_x != player->x || *out_z != player->z;
}

/*
 * LostCity Player.tryInteract — AP then OP against live target coords. No path
 * mutation except clear-on-success.
 *
 * allow_op_scenery mirrors the reference's allowOpScenery: locs/objs only OP
 * when true (post-move stall, or the packet-handler immediate try). Pathing
 * entities (npc/player) OP whenever operable, including the tick they arrive.
 *
 * Returns 1 when the interaction ran and was cleared.
 */
/*
 * An op that fires takes the chatbox from whatever a queue put there while the
 * op was latched.
 *
 * The op's packet already closed what was up when it arrived
 * (`ToriRSServer_WorldClearPendingAction`). What it cannot close is a chat box
 * a queued script opens AFTER it, while the player walks to the target or on
 * the very tick it is reached (the queue phase runs before the interaction).
 * This closes that one when a client's op fires. (The two recordings first
 * cited for it, index 4521 [281] and 4517 [3992], are a hit on the player on
 * the box's tick, which closes it by itself -- `hit_closes_chat`; a fight a
 * script re-arms is held behind the box instead -- `scripted`.)
 * And no recorded level-up box ever shares the chatbox with another chat
 * modal, or replaces one (214 sessions, about 1,440 boxes): an op's dialogue
 * is preceded by the box's close in every recording of one (index 4360
 * [1185], 4439 [328], 4457 [974], 4529 [763], 4603 [594], 4353 [455]).
 *
 * Without this the op's script ran while the box's script was parked on its
 * continue: an op that opens a dialogue (`~mesbox`) put its page over the box
 * and was dropped by the one-parked-script rule, and the page's continue then
 * resumed the LEVEL-UP script, whose end closed the op's page and let the next
 * queued box replace it (cox_lobby after `::maxstats`).
 *
 * Only the chat modal and a parked dialogue: a main modal open under a latched
 * op is a case no recording shows.
 */
/* Is a chat box up: the chat modal, or a dialogue parked on its continue? */
static int
chat_box_up(struct ToriRSServerPlayer const* player)
{
    struct SSVM_State const* parked = player->active_script;

    if( player->chatmodal_group > 0 )
        return 1;
    return parked && (parked->execution == SSVM_PAUSEBUTTON ||
                      parked->execution == SSVM_COUNTDIALOG ||
                      parked->execution == SSVM_NAMEDIALOG);
}

static void
interaction_close_chat_behind(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    if( player->mainmodal_group > 0 || player->sidemodal_group > 0 )
        return;
    if( !chat_box_up(player) )
        return;
    ToriRSServer_WorldCloseModal(srv);
}

static int
interaction_try(
    struct ToriRSServer* srv,
    int allow_op_scenery)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct ToriRSServerInteraction* interaction = &player->interaction;
    struct CollisionApproach approach;
    int target_x;
    int target_z;
    int reach_x;
    int reach_z;
    int size_x;
    int size_z;
    int distance;
    int trigger;
    int category;
    int reached;
    int under_pathing;

    if( interaction->kind == TORIRSSERVER_INTERACT_NONE )
        return 0;
    /* A script's latch (a fight's re-arm) waits behind a chat box, in both
     * rungs: the swing is held until the box closes (`scripted`). */
    if( interaction->scripted && chat_box_up(player) )
        return 0;

    if( !interaction_target(srv, &target_x, &target_z, &size_x, &size_z) )
    {
        /* The target is gone — an npc that just died is the common case. A
         * route queued to approach it (melee adjacency, or the "get to ap
         * range" walk on the way in) is aimed at a tile that no longer means
         * anything, and nothing else on this path would stop it: with the
         * interaction cleared, next tick's gate on `interaction.kind` is
         * false and advance_player keeps draining the queue regardless,
         * walking the player onto the corpse over the following ticks.
         * LostCity's invalid-target arm is `clearInteraction()` +
         * `unsetMapFlag()` (Player.ts processInteraction), so the flag goes
         * with the route. */
        route_abandoned(player);
        ToriRSServer_WorldInteractionClear(srv);
        return 1;
    }

    interaction->x = target_x;
    interaction->z = target_z;
    interaction_build_approach(srv, size_x, &approach);

    interaction_reach_position(srv, player, target_x, target_z, &reach_x, &reach_z);
    distance = distance_to_rect(reach_x, reach_z, target_x, target_z, size_x, size_z);
    under_pathing = (interaction->kind == TORIRSSERVER_INTERACT_NPC ||
                     interaction->kind == TORIRSSERVER_INTERACT_PLAYER) &&
                    distance == 0;

    /*
     * At range: content's chance to handle this without closing the distance.
     * Standing under a pathing entity is not approachable (LostCity
     * inApproachDistance). Only content can — the engine has no ranged
     * behaviour of its own — so a miss here just falls through to the walk.
     *
     * The range is the interaction's, not the constant: `p_aprange` narrows it
     * (see `ToriRSServerInteraction.ap_range`), and re-arms `ap_tried` so the
     * trigger fires again once the walk has closed to the range the script
     * asked for. That is the whole of the reference's ap loop — `tryInteract`
     * returns false when `apRangeCalled` is set, restores the waypoints and
     * leaves the target standing — and it is what every combat script is built
     * on: `[apnpc1,_]` opens with an `p_aprange` for the weapon's reach.
     */
    if( !under_pathing && !interaction->ap_tried && distance <= interaction->ap_range )
    {
        int ap_ok = 1;

        /* AP also requires approached() LoS. Player→npc for OPNPC/APNPC;
         * cast backwards when the mover is the npc (handled in npc_run_mode).
         * Player→player is the one pairing that went symmetric in 2019, and
         * it asks through its own predicate so PvM cannot inherit it. */
        if( interaction->kind == TORIRSSERVER_INTERACT_NPC )
        {
            ap_ok = ToriRSServer_SceneApproached(
                ToriRSServer_PlayerReachLevel(srv, player, target_x, target_z), reach_x,
                reach_z, target_x, target_z, 1, 1, size_x, size_z);
        }
        else if( interaction->kind == TORIRSSERVER_INTERACT_PLAYER )
        {
            ap_ok = ToriRSServer_SceneApproachedPvp(
                ToriRSServer_PlayerReachLevel(srv, player, target_x, target_z), reach_x,
                reach_z, target_x, target_z, 1, 1, 1, 1);
        }
        if( ap_ok )
        {
            interaction->ap_tried = 1;
            /* Cleared before the script rather than after, because it is the
             * script that sets it — `PathingEntity` resets it at the top of
             * every tick and `tryInteract` again before dispatching. */
            interaction->ap_range_called = 0;
            trigger = interaction_ap_trigger(interaction->kind, interaction->op,
                                             interaction->use_on, interaction->spell);
            /* A miss here has no fallback and needs none: "nothing bound at range"
             * is the ordinary case for almost every interaction in the game, and
             * what it means is "keep walking". It still reports once per
             * interaction under TORIRSSERVER_VERBOSE — once, because `ap_tried` latches
             * above and this runs on one tick of the walk rather than all of them. */
            if( trigger >= 0 )
            {
                unsigned serial = player->interaction_serial;
                struct ToriRSServerInteraction snapshot = *interaction;
                int ran = run_interaction_trigger(srv, &snapshot, trigger) !=
                          TORIRSSERVER_TRIGGER_NONE;
                /* The script may have replaced the interaction — `p_opnpc(2)` is
                 * how every combat script re-arms itself for the next swing, and
                 * a ranged one reaches it through THIS branch rather than the op
                 * one below. The clear used to be unconditional and ran after the
                 * script, so the re-arm was created and then thrown away in the
                 * same tick: a bow fired exactly once and the fight went quiet.
                 * (The op branch never had this because it clears *before*
                 * dispatching, which is the reference's order for both.)
                 *
                 * The reference is `Player.tryInteract`: it stashes whatever the
                 * script left in `target` as `nextTarget`, clears the waypoints,
                 * and restores it at the end of `processInteraction`. Here the
                 * new interaction is already in place, so keeping it is the whole
                 * of the restore — only the walk has to go. */
                if( player->interaction_serial != serial )
                {
                    route_abandoned(player);
                    return 1;
                }
                if( ran && !interaction->ap_range_called )
                {
                    route_abandoned(player);
                    ToriRSServer_WorldInteractionClear(srv);
                    return 1;
                }
            }
        }
    }

    reached = ToriRSServer_SceneReached(
        ToriRSServer_PlayerReachLevel(srv, player, target_x, target_z), reach_x, reach_z,
        target_x, target_z, &approach);
    /* Ground obj EXACT: standing on the tile. Retry 1x1 adjacent only when
     * we have finished trying to walk (no step this tick, no waypoints left)
     * — and never mutate `approach` itself: the re-route below must keep
     * routing EXACT, or a mid-walk adjacent check permanently redirects the
     * destination to a neighbour tile. */
    if( !reached && interaction->kind == TORIRSSERVER_INTERACT_OBJ && !player_has_waypoints(player) &&
        player->steps_taken == 0 )
    {
        struct CollisionApproach adjacent;

        ToriRSServer_SceneObjApproach(1, &adjacent);
        reached = ToriRSServer_SceneReached(
            ToriRSServer_PlayerReachLevel(srv, player, target_x, target_z), reach_x, reach_z,
            target_x, target_z, &adjacent);
    }

    if( !reached )
        return 0;

    /* Locs/objs wait for allowOpScenery; pathing entities act on arrival. */
    if( (interaction->kind == TORIRSSERVER_INTERACT_LOC ||
         interaction->kind == TORIRSSERVER_INTERACT_OBJ) &&
        !allow_op_scenery )
        return 0;

    {
        int op_num = interaction->op;
        int slot = interaction->npc_slot;
        enum ToriRSServerInteractionKind kind = interaction->kind;
        int target_id = interaction->target_id;
        int loc_x = interaction->x;
        int loc_z = interaction->z;
        int loc_level = interaction->level;
        int use_on = interaction->use_on;
        int spell = interaction->spell;
        int loc_trigger_type = target_id;
        /* The cast arm below dispatches through `run_interaction_trigger`, which
         * reads the interaction — and the clear a few lines down is what this
         * copy survives. Same reason the ap rung above snapshots. */
        struct ToriRSServerInteraction snapshot = *interaction;

        interaction_close_chat_behind(srv);

        /* Multiloc: scene entity / find stays BASE; the trigger lookup tries the
         * varbit-resolved child first (LostCity OpLocHandler + getOpTrigger gap
         * filled for osrs239 child-bound scripts like [oploc1,ernest_doorajar])
         * and the BASE second — run_loc_trigger_with_base, which both loc arms
         * below go through. `target_id` is that base. */
        if( kind == TORIRSSERVER_INTERACT_LOC )
        {
            loc_trigger_type = ToriRSServer_LocResolveTransform(player, target_id);
            if( loc_trigger_type < 0 )
                loc_trigger_type = target_id;
            category = ToriRSServer_LocCategory(loc_trigger_type);
        }
        else
        {
            /* Read before the clear below, with everything else the dispatch needs:
             * the interaction it is derived from does not survive to the switch. */
            category = interaction_category(interaction);
        }

        /*
         * Clear *before* running, not after. A script is allowed to start a new
         * interaction (`p_opnpc`), and clearing afterwards would throw away the
         * one it just asked for.
         */
        ToriRSServer_WorldInteractionClear(srv);
        route_abandoned(player);

        /*
         * A use-on takes its own arm and leaves before the switch below, rather
         * than growing a fourth case inside it.
         *
         * The reason is the miss: there is **no engine use-on behaviour** to fall
         * back to. `Player.defaultOp` answers an unbound `*u` with the message
         * and nothing else, and routing it into TORIRSSERVER_FALLBACK_OPNPC/OPOBJ
         * would hand "use a bucket on the goblin" to the greeting and "use a
         * bucket on the pile" to the pickup. (It named `TORIRSSERVER_FALLBACK_OPLOC`
         * first, with "would hand use-a-bucket-on-the-door to the door handler
         * and open it" — which is what the door handler did until it was
         * deleted; the loc arm below reaches the same message this one does
         * now.) The message is content's — `[proc,nothing_interesting_message]`
         * — reached through the same `ToriRSServer_Say` the other four literals moved
         * behind.
         *
         * The subject is the **target**, never the used item. That is
         * `Player.getOpTrigger` reading `type.id`/`type.category` off the loc,
         * npc or obj the interaction is against; the item reaches content only
         * as `last_useitem`/`last_useslot`.
         */
        /*
         * A cast takes the same shape of arm as a use-on and for the same
         * reason — there is no engine behaviour to fall back to — but the
         * trigger type is the *spell*, not the target. `[opnpct]` is what runs
         * when the caster is already adjacent; the reference notes its own
         * osrs-era `opnpct` triggers are unused and puts every spell on
         * `[apnpct]`, which the ap rung above has already tried by the time a
         * walk reaches here, so this is the melee-range case and the miss is the
         * common one.
         *
         * Through `run_interaction_trigger`, not a bare keyed lookup, and that
         * is a fix rather than a tidy-up: the keyed lookup can only find a
         * subject below `ssc_compile.c`'s `1 << 21` ceiling, and every spell
         * component in the tree is above it (a spellbook's is 14 million; the
         * Summoning familiar overlay's is 63 million). So the by-name rung is
         * the ONLY one that can match here, the ap rung has used it since it was
         * written, and this arm never did — an `[opnpct,<component>]` was
         * unreachable, and what the player got for walking all the way in was
         * "Nothing interesting happens".
         */
        if( spell )
        {
            int ap = interaction_ap_trigger(kind, op_num, 0, spell);

            if( ap < 0 || run_interaction_trigger(srv, &snapshot, ap + 7) == TORIRSSERVER_TRIGGER_NONE )
                ToriRSServer_Say(srv, "nothing_interesting_message", NULL);
            return 1;
        }

        if( use_on )
        {
            int ap = interaction_ap_trigger(kind, op_num, 1, 0);
            int trigger_type = kind == TORIRSSERVER_INTERACT_LOC ? loc_trigger_type : target_id;
            int ran = TORIRSSERVER_TRIGGER_NONE;

            /*
             * A loc use-on goes through `run_trigger_on_loc`, exactly as the
             * `[oploc<n>]` arm below does, and for the same reason: only that
             * entry point hands the script its active loc. This arm used to
             * call `ToriRSServer_ScriptsRunTrigger`, whose last parameter is the
             * *npc* slot — which is -1 for a loc — so every `[oplocu]` script
             * tree-wide ran with no active loc and the first `loc_param`,
             * `loc_coord`, `loc_angle`, `loc_shape`, `loc_change` or `loc_del`
             * in it aborted with "requires an active entity".
             *
             * The comment in torirs_server_scripts.c's dispatch records this exact
             * class of bug being fixed for `[oploc<n>]`/`[aploc<n>]` on
             * 2026-08-02; the use-on arm was missed, and stayed broken because
             * the only symptom is an abort on the *second* line of a script —
             * the trigger binds and matches, so it reads as a content bug.
             * `[aplocu]` was never affected: it resolves through
             * `run_interaction_trigger`, which already branches on LOC.
             */
            if( ap >= 0 )
            {
                if( kind == TORIRSSERVER_INTERACT_LOC )
                    /* `[oplocu,<wrapper>]` after `[oplocu,<child>]` — see
                     * run_loc_trigger_with_base. 63 of the pack's 81 wrapper-bound
                     * use-ons have no child binding at all, the Golem's statuette
                     * alcove among them. */
                    ran = run_loc_trigger_with_base(
                        srv, ap + 7, trigger_type, category, target_id,
                        find_interaction_loc(loc_x, loc_z, loc_level, target_id));
                else if( kind == TORIRSSERVER_INTERACT_PLAYER )
                    ran = run_player_useon_trigger(srv, &snapshot, ap + 7);
                else
                    ran = ToriRSServer_ScriptsRunTrigger(srv, ap + 7, trigger_type, category, slot);
            }
            if( ran == TORIRSSERVER_TRIGGER_NONE )
                ToriRSServer_Say(srv, "nothing_interesting_message", NULL);
            return 1;
        }

        /* No claim is asked before the trigger: a Treasure Trails target's
         * own handler opens with the clue check (tools/trail_claim_gates.py),
         * so the clue's dialogue is that handler's run, not a script started
         * here ahead of it. */
        switch( kind )
        {
        case TORIRSSERVER_INTERACT_NPC:
            if( ToriRSServer_ScriptsFallback(
                    srv, TORIRSSERVER_FALLBACK_OPNPC,
                    ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_OPNPC1 + (op_num - 1),
                                                target_id, category, slot)) )
                interaction_engine_npc(srv, slot, op_num);
            break;
        case TORIRSSERVER_INTERACT_LOC:
            /* No fallback row since 2026-08-02: doors, ladders and bank booths
             * are all content, so a loc op that binds nothing gets the
             * reference's own answer for one — `Player.defaultOp`, which is the
             * message and nothing else. Same shape as the use-on arm above, and
             * `FAILED` deliberately says nothing: a script that aborted has
             * already had its turn.
             *
             * The child-then-base ladder is run_loc_trigger_with_base's: 211 of
             * the pack's 339 wrapper-bound `[oploc<n>]` scripts have no child
             * binding, so the message below was the whole of what they did. */
            if( run_loc_trigger_with_base(srv, SS_TRIGGER_OPLOC1 + (op_num - 1), loc_trigger_type,
                                          category, target_id,
                                          find_interaction_loc(loc_x, loc_z, loc_level,
                                                               target_id)) ==
                TORIRSSERVER_TRIGGER_NONE )
                ToriRSServer_Say(srv, "nothing_interesting_message", NULL);
            break;
        case TORIRSSERVER_INTERACT_OBJ:
        {
            /* The pile the click named, handed to the script as its active obj
             * — `Player.getOpTrigger` sets `state.activeObj` for the obj arm the
             * same way it sets `activeNpc` for the npc one. Without it every
             * `obj_*` opcode aborts on the VM's require-an-active-obj check and
             * `[opobj<n>]` can only be written blind. */
            int obj_slot =
                ToriRSServer_WorldGroundFind(srv, player, loc_x, loc_z, loc_level, target_id);
            int result;

            srv->pending_active_obj =
                obj_slot >= 0 ? ToriRSServer_WorldObjHandle(srv, obj_slot) : 0;
            result = ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_OPOBJ1 + (op_num - 1),
                                                 target_id, category, -1);
            srv->pending_active_obj = 0;
            /*
             * No fallback, and this is the only one of the three arms that has
             * none — `TORIRSSERVER_FALLBACK_OPOBJ` was deleted here. A miss is
             * `Player.defaultOp` exactly: the message and nothing else. The
             * walk still happened (this runs on arrival), which is also the
             * reference's shape.
             *
             * `TORIRSSERVER_TRIGGER_FAILED` deliberately does NOT speak. A script
             * that aborted is a content bug, and printing "nothing interesting
             * happens" over it is the indistinguishability §3.18 exists to
             * remove — the abort already reports itself.
             */
            if( result == TORIRSSERVER_TRIGGER_NONE )
                ToriRSServer_Say(srv, "nothing_interesting_message", NULL);
            break;
        }
        case TORIRSSERVER_INTERACT_PLAYER:
            /* No engine verb and no fallback: everything a player can do to
             * another player is content's (`Player.defaultOp` for the miss).
             * The subject is -1 — an `[opplayer<n>]` binds on the trigger alone,
             * there being no player "type" to key on. */
            if( ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_OPPLAYER1 + (op_num - 1), -1,
                                            category, -1) == TORIRSSERVER_TRIGGER_NONE )
                ToriRSServer_Say(srv, "nothing_interesting_message", NULL);
            break;
        default:
            break;
        }
    }
    return 1;
}

/*
 * LostCity Player.pathToPathingTarget — SMART repath at the last waypoint only
 * (Tests 29/30). Full walk_to_approach, not one adjacent tile: a one-tile aim
 * forced walk-speed chase after the first arrival and stacked the player on a
 * mover that stepped onto the stale dest (same deadlock combat already fixed).
 */
void
interaction_path_to_pathing_target(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct ToriRSServerInteraction* interaction = &player->interaction;
    struct CollisionApproach approach;
    int target_x;
    int target_z;
    int size_x;
    int size_z;

    if( interaction->kind != TORIRSSERVER_INTERACT_NPC &&
        interaction->kind != TORIRSSERVER_INTERACT_PLAYER )
        return;
    if( player->waypoint_index > 0 )
        return;
    if( !interaction_target(srv, &target_x, &target_z, &size_x, &size_z) )
    {
        /* See the matching comment in interaction_try: a stale target must
         * drop any route queued toward it, or advance_player keeps walking
         * the player there with nothing left to supervise the queue. */
        steps_clear(player);
        ToriRSServer_WorldInteractionClear(srv);
        return;
    }

    interaction->x = target_x;
    interaction->z = target_z;
    /*
     * Standing inside the target's footprint.
     *
     * Under `under_target_routes_out` this is not a case at all: the approach
     * the line below builds is the exclusive rectangle (shape -2), whose
     * `reached` refuses every overlapping tile, so the ordinary BFS floods
     * across the footprint — a plain npc writes NPC_OCC and the player mover
     * never reads it — and terminates on the first perimeter tile it pops.
     * Expansion order W/E/S/N makes that the nearest face, and a tie resolves
     * west before east before south before north. One straight run, so it
     * compresses to a single corner waypoint and a running player clears it two
     * tiles per tick.
     *
     * Falling through rather than routing here is deliberate: the exit and the
     * approach are the same call, which is exactly the reference's claim that
     * there is no under-target branch on the player side.
     */
    if( !ToriRSServer_SceneFeatures()->under_target_routes_out &&
        distance_to_rect(player->x, player->z, target_x, target_z, size_x, size_z) == 0 )
    {
        interaction_random_walk(srv);
        return;
    }
    interaction_build_approach(srv, size_x, &approach);
    /* Off-deck targets are handled inside WalkToApproach: the rider closes
     * DECK distance toward the rail tile nearest the target instead of
     * flooding across two coordinate spaces. */
    ToriRSServer_WorldWalkToApproach(srv, target_x, target_z, &approach);
}

/*
 * Keep closing distance after a failed try: re-flood when empty or blocked, or
 * give up with cannot_reach_message. Movers are re-aimed by
 * interaction_path_to_pathing_target before the step; this is stall recovery.
 */
static void
interaction_continue_or_give_up(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct ToriRSServerInteraction* interaction = &player->interaction;
    struct CollisionApproach approach;
    int target_x;
    int target_z;
    int reach_x;
    int reach_z;
    int off_deck;
    int size_x;
    int size_z;
    int reached;

    if( interaction->kind == TORIRSSERVER_INTERACT_NONE )
        return;
    if( !interaction_target(srv, &target_x, &target_z, &size_x, &size_z) )
    {
        /* See the matching comment in interaction_try: a stale target must
         * drop any route queued toward it, or advance_player keeps walking
         * the player there with nothing left to supervise the queue. */
        steps_clear(player);
        ToriRSServer_WorldInteractionClear(srv);
        return;
    }

    interaction->x = target_x;
    interaction->z = target_z;
    interaction_build_approach(srv, size_x, &approach);
    off_deck = interaction_reach_position(srv, player, target_x, target_z, &reach_x, &reach_z);
    reached = ToriRSServer_SceneReached(
        ToriRSServer_PlayerReachLevel(srv, player, target_x, target_z), reach_x, reach_z,
        target_x, target_z, &approach);
    if( srv->verbose )
        fprintf(stderr,
                "torirsserver: reach kind=%d target=%d,%d lvl=%d from=%d,%d approach=%d %dx%d "
                "shape=%d sides=%d from_flags=0x%x -> %d\n",
                interaction->kind, target_x, target_z,
                ToriRSServer_PlayerReachLevel(srv, player, target_x, target_z), reach_x, reach_z,
                approach.kind, approach.loc_width, approach.loc_length, approach.loc_shape,
                approach.blocked_sides,
                (unsigned)ToriRSServer_SceneTileFlags(
                    ToriRSServer_PlayerReachLevel(srv, player, target_x, target_z), reach_x, reach_z),
                reached);
    if( !reached && interaction->kind == TORIRSSERVER_INTERACT_OBJ && !player_has_waypoints(player) &&
        player->steps_taken == 0 )
    {
        struct CollisionApproach adjacent;

        ToriRSServer_SceneObjApproach(1, &adjacent);
        reached = ToriRSServer_SceneReached(
            ToriRSServer_PlayerReachLevel(srv, player, target_x, target_z), reach_x, reach_z,
            target_x, target_z, &adjacent);
    }
    if( reached )
        return;

    /*
     * An off-deck target: the distance a rider CAN close is deck distance —
     * walk toward the rail tile nearest the target's projection, exactly
     * what the WalkToApproach seam queues. Give up with cannot_reach only
     * once that rail tile is reached (or unreachable) and the target still
     * is not — the root's own "walk as near as the flood gets, then admit
     * it" order.
     */
    if( off_deck )
    {
        struct ToriRSServerVessel* deck =
            ToriRSServer_VesselAtTile(srv, player->x, player->z);
        int rail_x = player->x;
        int rail_z = player->z;

        if( deck )
            vessel_closest_deck_tile(deck, target_x, target_z, &rail_x, &rail_z);
        if( srv->verbose )
            fprintf(stderr,
                    "torirsserver: rail-continue rail=%d,%d player=%d,%d wp=%d blocked=%d steps=%d\n",
                    rail_x, rail_z, player->x, player->z, player_has_waypoints(player),
                    player_waypoint_step_blocked(player), player->steps_taken);
        if( (player->x != rail_x || player->z != rail_z) &&
            (!player_has_waypoints(player) ||
             (player->steps_taken == 0 && player_waypoint_step_blocked(player))) )
        {
            ToriRSServer_WorldWalkTo(srv, rail_x, rail_z);
            if( player_has_waypoints(player) )
                return;
        }
        else if( player_has_waypoints(player) || player->steps_taken > 0 )
            return; /* still closing deck distance */
        ToriRSServer_Say(srv, "cannot_reach_message", NULL);
        ToriRSServer_WorldInteractionClear(srv);
        player->clear_map_flag = 1;
        return;
    }

    /*
     * Re-flood when empty or truly blocked — not merely steps_taken==0 on a
     * fresh walk_to_approach (that truncate forced walk-only op approaches).
     * Full corner path so run can take two tiles/tick.
     */
    if( !player_has_waypoints(player) ||
        (player->steps_taken == 0 && player_waypoint_step_blocked(player)) )
    {
        int path_x[TORIRSSERVER_STEP_MAX];
        int path_z[TORIRSSERVER_STEP_MAX];
        int arrive_x = target_x;
        int arrive_z = target_z;
        int n = ToriRSServer_SceneRouteOp(player->level, player->x, player->z, target_x, target_z,
                                       &approach, path_x, path_z, TORIRSSERVER_STEP_MAX, &arrive_x,
                                       &arrive_z);
        if( n > 0 )
        {
            queue_path_as_waypoints(player, path_x, path_z, n);
            player->dest_x = arrive_x;
            player->dest_z = arrive_z;
            return;
        }
        if( player->steps_taken == 0 )
        {
            ToriRSServer_Say(srv, "cannot_reach_message", NULL);
            ToriRSServer_WorldInteractionClear(srv);
            player->clear_map_flag = 1;
            player->dest_x = -1;
            player->dest_z = -1;
            player->waypoint_index = -1;
        }
    }
}

/**
 * Resolve the pending interaction if it is already in range, else leave the
 * walk alone (recover a stalled route if needed).
 *
 * The selftests call this to drive one click to its result without a tick.
 * Packet handlers do NOT: a packet is handled between ticks, with `srv->tick`
 * still the finished tick, and resolving there ran the op a tick early on every
 * clock (handle_opnpc). Per-tick chase is phase_player: try →
 * pathToPathingTarget → move → try (LostCity processInteraction).
 */
void
ToriRSServer_WorldProcessInteraction(struct ToriRSServer* srv)
{
    /* A click that arrives while the player is delayed only latches: the
     * trigger must not start on top of the parked script (Player.ts:1257,
     * tryInteract behind canAccess). phase_player tries it once the delay is
     * over -- see `player_delayed_blocks_packet` for why it is not refused. */
    if( player_delayed(srv, srv->active_player) )
    {
        if( srv->verbose )
            fprintf(stderr, "torirsserver: interaction latched: player is delayed "
                            "(p_delay until tick %d)\n",
                    srv->active_player->delayed_until);
        return;
    }
    /*
     * Face the target before trying it, as `phase_player` does at the top of
     * the turn (LostCity setFaceEntity ahead of processInteraction). A cast or
     * a bow shot already in range resolves right here and clears the
     * interaction, so no later derivation would ever see the npc: the caster
     * fired at a monster behind them without turning. `face_entity_held` keeps
     * the next derivation from releasing the latch before it has shipped.
     */
    ToriRSServer_PlayerSetFaceEntity(srv->active_player);
    srv->active_player->face_entity_held = srv->active_player->face_entity >= 0;
    if( interaction_try(srv, 1) )
        return;
    interaction_continue_or_give_up(srv);
}

/* ------------------------------------------------------------------ */
/* Run energy                                                          */
/* ------------------------------------------------------------------ */

/*
 * The graceful restore bonus the worn inv earns, in percent: each worn obj's
 * `graceful_energy_restore` param (player/configs/weight_reducing.obj), plus
 * the set's 10 when six slots answer.
 */
static int
player_graceful_restore_boost(const struct ToriRSServerPlayer* player)
{
    int param = ToriRSServer_Ids()->param_graceful_energy_restore;
    int percent = 0;
    int pieces = 0;

    for( int i = 0; i < TORIRSSERVER_WORN_SLOTS; i++ )
    {
        const struct ToriRSServerObjParam* row;

        if( player->worn[i].obj_id < 0 )
            continue;
        row = ToriRSServer_ObjParam(player->worn[i].obj_id, param);
        if( !row || row->ival <= 0 )
            continue;
        percent += row->ival;
        pieces++;
    }
    return ToriRSServer_RunEnergyGracefulBoost(percent, pieces);
}

/* A worn ring of endurance holding at least `^ring_of_endurance_passive_charges`
 * (500). The charges are the ring's own item var, keyed by its obj, which is
 * where ring_of_endurance.rs2's ~charges_item_set put them. */
static int
player_ring_of_endurance_passive(const struct ToriRSServerPlayer* player)
{
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();
    const struct ToriRSServerItem* ring = &player->worn[TORIRSSERVER_WEAR_RING];

    if( ring->obj_id < 0 || ring->obj_id != ids->obj_ring_of_endurance )
        return 0;
    return ToriRSServer_ItemGetVar(ring, ids->obj_ring_of_endurance) >=
           ids->ring_of_endurance_passive_charges;
}

/*
 * Everything the player is carrying, in grams, worn items included.
 *
 * The weights come out of the obj records themselves (config opcode 75), which
 * is why there is no table here: a cape weighs what OldSchool says a cape
 * weighs. Weight-reducing items are negative in the cache and stay negative,
 * so the total can go below zero; the drain formula clamps.
 */
int
player_weight_grams(const struct ToriRSServerPlayer* player)
{
    int total = 0;

    /* Stackable objs are weightless and a non-stackable stack weighs its count.
     * Reference: Player.ts:640-645 — `if (!type || type.stackable) continue;`
     * then `this.runweight += type.weight * item.count`. Ignoring both made a
     * thousand coins weigh a thousand times a coin, and a stack of anything
     * weigh one. */
    for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
    {
        const struct ToriRSServerObjInfo* info;

        if( player->inv[i].obj_id < 0 )
            continue;
        info = ToriRSServer_ObjInfo(player->inv[i].obj_id);
        if( info->stackable )
            continue;
        total += info->weight * player->inv[i].count;
    }
    /* Worn equipment is one per slot, and worn stackables (ammo) are the same
     * weightless case. */
    for( int i = 0; i < TORIRSSERVER_WORN_SLOTS; i++ )
    {
        const struct ToriRSServerObjInfo* info;

        if( player->worn[i].obj_id < 0 )
            continue;
        info = ToriRSServer_ObjInfo(player->worn[i].obj_id);
        if( info->stackable )
            continue;
        total += info->weight;
    }
    return total;
}

/*
 * One tick of energy. WHICH arithmetic is an era decision, and it lives in the
 * feature table: `run_energy_model`, enum ToriRS_RunEnergyModel, implemented in
 * torirs_server_runenergy.c and overridable per boot with TORIRSSERVER_RUN_ENERGY.
 *
 *              drain per running tick               restore per idle tick
 *   classic    67 + 67*kg/64  (kg 0..64)            agility/6 + 8
 *   osrs2025   (60 + 67*kg/64) * (1 - agility/300)  agility/10 + 15
 *
 * and then the worn effects, which are content's data and the same under both:
 * a stamina dose (drain x0.3) or else a ring of endurance at 500+ charges
 * (drain x0.85), and the graceful pieces' restore bonus (+3/4% a piece, +30%
 * for the set). `kg` is everything carried and worn, and worn weight-reducing
 * gear is its `_worn` twin by the time it gets here (weight_reducing.enum), so
 * a graceful set counts at -25 kg rather than its carried +3.7.
 *
 * Under classic an unencumbered player gets a hair over 149 running ticks from
 * full and a fully-laden one about half that; under osrs2025 the same player at
 * level 99 gets around 250, which is the whole point of the 2025 rework and the
 * reason Agility is worth training outside its own courses.
 *
 * ⚠️ THE REFERENCES DISAGREE about the classic pair, and it is LostCity's that
 * is implemented. Recorded because it decided the shape of the classic line:
 *
 *   LostCity   67 + 67*kg/64  (kg 0..64)         agility/6 + 8      <- classic
 *   OpenRune   64 + min(g,6400)/10000            computes a value, then discards
 *              (RunEnergy.kt:41-42)              it and adds a flat 500 (:51-55)
 *
 * LostCity's drain is strongly weight-dependent (67..134, a 2x span); OpenRune's
 * is not (64..64.64), which makes carried weight almost free. The 67 + 67*w/64
 * form is the widely-attested 2004 one, so it is the one kept. OpenRune's
 * restore is not usable as an authority at all — `recovery` is computed and
 * never read, so its effective rate is a flat 500/tick regardless of Agility.
 *
 * Everything else here is shared by both models, because none of it changed.
 *
 * Energy is spent ONCE PER TICK, not per step. The reference charges the loss
 * in the `else` of `stepsTaken < 2` (Player.ts:705-713), so covering two tiles
 * *is* the base cost — multiplying by the step count charged twice for the
 * only case that can ever reach the branch, and emptied the bar at about
 * 1.98 %/tick instead of 0.99 %.
 *
 * The branch is `move_count < 2`, not `move_count == 0`: a player who runs but
 * has only one tile left to cover regenerates, because a one-tile tick is a
 * walk however the toggle is set.
 *
 * Reaching zero clears the toggle rather than merely refusing to run, which is
 * what makes the orb go dark instead of the player silently walking with a lit
 * orb.
 */
static void
run_energy_tick(
    struct ToriRSServer* srv,
    int run_steps)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int model = ToriRSServer_SceneFeatures()->run_energy_model;
    /* Base level, not boosted: an agility potion neither speeds recovery nor
     * slows the burn. Reference: Player.ts:707 uses `baseLevels[AGILITY]`. */
    int agility = player->stat_level[TORIRSSERVER_STAT_AGILITY];

    /* A delayed player neither burns nor recovers. Reference: Player.ts:703,
     * `if (this.delayed) return;`. */
    if( player->delayed_until > srv->tick )
        return;

    if( run_steps >= 2 )
    {
        /* Clamped inside the model; a weight-reducing set can total negative. */
        int drain =
            ToriRSServer_RunEnergyDrain(model, player_weight_grams(player) / 1000, agility);

        /*
         * Stamina potion: wiki says drain is cut 70% while `%stamina_active`
         * is armed. Content owns the duration countdown
         * (player/scripts/consumption/inferno_potions.rs2's
         * `[timer,stamina_expire]`) and only ever writes 0 or 1 here; this is
         * the one piece of the effect a script cannot express, since
         * run-energy drain itself has no content-facing op.
         *
         * `stamina_active` is a **varbit** (25, a bit of
         * `inferno_temp_noprotect_transmit`), which content's own `%` prefix
         * hides — the name resolves in both namespaces from a script and only
         * one of them from here. This read was
         * `player->varps[ToriRSServer_WorldVarp("stamina_active")]`, and
         * `ToriRSServer_WorldVarp` is a varp lookup: it answered -1 for a varbit
         * name and the drain was decided by `varps[-1]`, the int before the
         * array. It read nonzero, so every player in the world ran at the
         * potion rate — 40 instead of 134 — and no potion was involved.
         */
        drain = ToriRSServer_RunEnergyDrainModified(
            drain,
            ToriRSServer_VarbitGet(player, ToriRSServer_Ids()->varbit_stamina_active),
            player_ring_of_endurance_passive(player));

        player->run_energy -= drain;
        if( player->run_energy <= 0 )
        {
            /* The toggle goes dark; `running` is left alone. It is THIS tick's
             * traversal, already taken, and the encoder reads it to decide the
             * step's speed: clearing it here tagged the last two-tile run
             * `temp=walk`, and the client walked it a tile behind. The next
             * advance_player recomputes it from the dark toggle. */
            player->run_energy = 0;
            player->run_toggle = 0;
            ToriRSServer_WorldSetVarp(srv, ToriRSServer_WorldVarp("varp_option_run"), 0);
        }
    }
    else if( player->run_energy < TORIRSSERVER_RUN_ENERGY_MAX )
    {
        player->run_energy += ToriRSServer_RunEnergyRestoreBoosted(
            ToriRSServer_RunEnergyRestore(model, agility), player_graceful_restore_boost(player));
        if( player->run_energy > TORIRSSERVER_RUN_ENERGY_MAX )
            player->run_energy = TORIRSSERVER_RUN_ENERGY_MAX;
    }

    /* `p_temprun` lapses under 1% (Player.ts:720, `runenergy < 100`), after
     * the drain and below the delayed early return, as the reference's
     * updateEnergy orders it. */
    if( player->run_energy < 100 )
        player->temp_run = 0;
}

/* Put the orb's two numbers on the wire when one of them moved -- energy in
 * the hundredths it is kept in, as Jagex sends it: every tick it changes
 * (RSProx index 4591, rev 242: 970 sends, none a repeat, +19 a tick restoring
 * at 9410, 9429, ...). This used to round to whole percents (a send per ~1%),
 * a rev-230 mock's bandwidth saving; RuneLite's run-energy estimates read the
 * hundredths. */
static void
run_energy_flush(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int energy = player->run_energy;
    /* Kilograms, not grams. UPDATE_RUNWEIGHT's value is read back by CS2's
     * RUNWEIGHT_VISIBLE, and the gameframe prints that with "kg" after it —
     * sending grams put "31892 kg" beside a player carrying 32. */
    int weight = player_weight_grams(player) / 1000;

    if( energy != player->run_energy_sent )
    {
        player->run_energy_sent = energy;
        ToriRSServer_SendRunEnergy(srv->active_player, energy);
    }
    if( weight != player->run_weight_sent )
    {
        player->run_weight_sent = weight;
        ToriRSServer_SendRunWeight(srv->active_player, weight);
    }
}

/* Resolve the exact next tile toward the current waypoint without occupying
 * it. Controller-style content needs this seam before each tile: the route's
 * destination is not necessarily the next step, and a running tick can cross
 * two independently gated tiles. */
static int
player_plan_step(
    struct ToriRSServerPlayer* player,
    int* next_x,
    int* next_z)
{
    int wp_x;
    int wp_z;
    int dx;
    int dz;
    int dir;
    int try_dx;
    int try_dz;
    int extra;

    assert(player);
    extra = player_step_extra(player);
    if( player->waypoint_index < 0 )
        return -1;

    wp_x = player->waypoints[player->waypoint_index].x;
    wp_z = player->waypoints[player->waypoint_index].z;
    if( wp_x == player->x && wp_z == player->z )
    {
        player->waypoint_index--;
        if( player->waypoint_index < 0 )
            return -1;
        wp_x = player->waypoints[player->waypoint_index].x;
        wp_z = player->waypoints[player->waypoint_index].z;
    }

    dx = wp_x > player->x ? 1 : (wp_x < player->x ? -1 : 0);
    dz = wp_z > player->z ? 1 : (wp_z < player->z ? -1 : 0);
    if( dx == 0 && dz == 0 )
        return -1;

    /* Prefer the diagonal when both axes differ. */
    try_dx = dx;
    try_dz = dz;
    dir = ToriRSServer_StepDirection(try_dx, try_dz);
    if( dir >= 0 &&
        ToriRSServer_SceneCanStepExtra(player->level, player->x, player->z, dir, extra) )
        goto planned;

    /* Cardinally: E/W first, then N/S — PathingEntity.takeStep order. */
    if( dx != 0 )
    {
        try_dx = dx;
        try_dz = 0;
        dir = ToriRSServer_StepDirection(try_dx, try_dz);
        if( dir >= 0 &&
            ToriRSServer_SceneCanStepExtra(player->level, player->x, player->z, dir, extra) )
            goto planned;
    }
    if( dz != 0 )
    {
        try_dx = 0;
        try_dz = dz;
        dir = ToriRSServer_StepDirection(try_dx, try_dz);
        if( dir >= 0 &&
            ToriRSServer_SceneCanStepExtra(player->level, player->x, player->z, dir, extra) )
            goto planned;
    }

    return -1;

planned:
    *next_x = player->x + try_dx;
    *next_z = player->z + try_dz;
    return dir;
}

/* The client's angle for a step direction (ToriRSServer_StepDirection's
 * numbering: 0 NW .. 7 SE): 0 south, 512 west, 1024 north, 1536 east. */
static int
step_angle(int dir)
{
    static const int k_angle[8] = { 768, 1024, 1280, 512, 1536, 256, 0, 1792 };

    assert(dir >= 0);
    assert(dir <= 7);
    return k_angle[dir];
}

/* The client's angle for looking along (dx, dz): 0 south, 512 west, 1024
 * north, 1536 east -- the same sum `player_face_release` sends. */
static int
angle_toward(double dx, double dz)
{
    return (int)lround(atan2(-dx, -dz) * 1024.0 / 3.14159265358979323846) & 2047;
}

/* Consume one planned step, recording its direction so PLAYER_INFO can spell
 * it out. Port of PathingEntity.validateAndAdvanceStep / takeStep: prefer the
 * diagonal, then E/W, then N/S, and retain a blocked route because another
 * actor may only occupy the tile temporarily. */
static int
player_take_step(struct ToriRSServerPlayer* player)
{
    int next_x;
    int next_z;
    int dir;
    int prev_x;
    int prev_z;

    assert(player);
    prev_x = player->x;
    prev_z = player->z;
    dir = player_plan_step(player, &next_x, &next_z);
    /* A zone the script debugger halted is a wall to everyone outside it: the
     * player stops at its edge with the route kept, as at any blocked tile. */
    if( dir >= 0 &&
        ToriRSServer_DebugHaltRefusesStep(prev_x, prev_z, next_x, next_z, player->level) )
        dir = -1;
    if( dir < 0 )
    {
        player->last_step_x = prev_x;
        player->last_step_z = prev_z;
        return -1;
    }

    player_set_occupancy(player, 0);
    player->x = next_x;
    player->z = next_z;
    player_set_occupancy(player, 1);
    player->last_step_x = prev_x;
    player->last_step_z = prev_z;
    if( player->waypoint_index >= 0 &&
        player->x == player->waypoints[player->waypoint_index].x &&
        player->z == player->waypoints[player->waypoint_index].z )
        player->waypoint_index--;
    return dir;
}

/*
 * A dodge (`p_dodgewindow`): the move click handled this tick, inside the
 * window, takes up to three steps of its route now, as one exact move --
 * the roll over 15 cycles for two or three tiles, the strafe over 8 for one
 * -- and leaves the rest of the route for the next tick's ordinary steps.
 *
 * The Blood Moon Rises' Drakan (RSProx 4262, the recorder's own clicks):
 * the click is filed on the dodge's own tick, 360 dodges, two or three tiles
 * of the route (a click (1,5) away lands at (0,3), the route's third step),
 * one-tile strafes, and the run to the click on the next tick (33105 ->
 * 33106, 33129 -> 33130). A route already being walked never dodges.
 * Ezekiel's raiders the same, 3 tiles at most (4300 [908], 4301 [132]).
 *
 * It lands when the click is handled (handle_move), before the npcs and
 * every player's turn, not in advance_player: a hazard judged this tick
 * finds the dodger where the dodge put them and a walker where they stood.
 * Ezekiel's sword bands, every flight tick of 4300..4315: a roll or strafe
 * out of a band 0 hits in 20, a run out of one hit 6/6 (4314 [1276],
 * [1277]; 4315 [2677], [2745], [4586], [4587]), a run into one 0/17
 * (ez_dodge_band.py). Run from advance_player, the room tick (a raider's
 * queue, ahead of the move) judged every roll on the tile it left.
 */
/* Whether a click handled now is inside a `p_dodgewindow` or, from where
 * the player stands, a `p_dodgezone`. */
static int
player_in_dodge_window(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    if( srv->tick >= player->dodge_from_tick && srv->tick <= player->dodge_to_tick )
        return 1;
    for( int i = 0; i < TORIRSSERVER_DODGE_ZONE_MAX; i++ )
    {
        if( srv->tick < player->dodge_zones[i].from_tick || srv->tick > player->dodge_zones[i].to_tick )
            continue;
        if( player->level == player->dodge_zones[i].level && player->x >= player->dodge_zones[i].x0 &&
            player->x <= player->dodge_zones[i].x1 && player->z >= player->dodge_zones[i].z0 &&
            player->z <= player->dodge_zones[i].z1 )
            return 1;
    }
    return 0;
}

/* The yaw (0 south, 512 west, 1024 north, 1536 east) from the player's
 * tile to what they face -- an npc's middle or a player -- or -1. */
static int
player_face_entity_yaw(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    double tx;
    double tz;
    int yaw;

    if( player->face_entity < 0 )
        return -1;
    if( player->face_entity >= TORIRSSERVER_FACE_PLAYER_BASE )
    {
        struct ToriRSServerPlayer const* other =
            &srv->players[player->face_entity - TORIRSSERVER_FACE_PLAYER_BASE];

        if( !other->active )
            return -1;
        tx = other->x;
        tz = other->z;
    }
    else
    {
        struct ToriRSServerNpc const* npc = &srv->npcs[player->face_entity];

        if( !npc->active )
            return -1;
        tx = npc->x + (npc->size - 1) / 2.0;
        tz = npc->z + (npc->size - 1) / 2.0;
    }
    if( tx == player->x && tz == player->z )
        return -1;
    /* Toward zero, as the dodge's own angle (130 of 131 to the unit). */
    yaw = (int)(atan2(player->x - tx, player->z - tz) * 1024.0 / M_PI);
    return yaw & 2047;
}

static int
player_dodge(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    int from_x = player->x;
    int from_z = player->z;
    int steps = 0;
    int dx;
    int dz;
    int yaw;
    int face_yaw;

    if( player->dodge_tick == srv->tick || !player_in_dodge_window(srv, player) ||
        !player_has_waypoints(player) )
        return 0;
    /* What would stop the walk in phase_player stops the dodge. */
    if( player->action_locked || player->stun_ticks > 0 )
        return 0;
    /* From the tile the dodge leaves (145 of 148 recorded). */
    face_yaw = player_face_entity_yaw(srv, player);
    while( steps < 3 && player_has_waypoints(player) )
    {
        if( player_take_step(player) < 0 )
            break;
        steps++;
    }
    if( steps == 0 )
        return 0;
    dx = player->x - from_x;
    dz = player->z - from_z;
    /* The yaw of the way it goes, 0 south, 512 west, 1024 north, 1536 east
     * (4262: north 1024, (-2, +1) 663; Ezekiel's 248 rolls). A strafe hops
     * backwards, facing the other way, and four more (Ezekiel's 205 strafes,
     * all eight ways: north 4, east 516, north-east 260, south 1028). Cut
     * toward zero, not rounded: (2, -1) is 1688, (-2, -1) 360 (248/248). */
    yaw = (int)(atan2((double)-dx, (double)-dz) * 1024.0 / M_PI);
    if( steps < 2 )
        yaw += 1028;
    yaw &= 2047;
    /* A dodge out of a fight turns the player to face what they fought, as an
     * angle, in place of the face's reset an ordinary walk away sends: 145 of
     * 148 dodges that broke a face (Ezekiel's middle, a sword), none where
     * there was none to break (RSProx 4300..4315). */
    if( face_yaw >= 0 )
    {
        player->face_entity = -1;
        player->face_angle = face_yaw;
        player->face_angle_instant = 0;
        player->masks |= TORIRSSERVER_PMASK_FACE_ANGLE;
    }
    player->exact_start_x = from_x;
    player->exact_start_z = from_z;
    player->exact_end_x = player->x;
    player->exact_end_z = player->z;
    player->exact_start_cycle = 0;
    player->exact_end_cycle = steps >= 2 ? 15 : 8;
    /* The classic block's four ways: the nearest. */
    player->exact_direction = ((yaw + 256) & 2047) / 512 == 0   ? 2
                              : ((yaw + 256) & 2047) / 512 == 1 ? 3
                              : ((yaw + 256) & 2047) / 512 == 2 ? 0
                                                                : 1;
    player->exact_yaw = yaw;
    player->place_dirty = 1;
    player->masks |= TORIRSSERVER_PMASK_EXACT_MOVE;
    {
        int seq = steps >= 2 ? player->dodge_seq_roll : player->dodge_seq_strafe;

        if( ToriRSServer_AnimPlayPlayer(player, seq, 0) )
            ToriRSServer_TicklogPlayerAnim(srv, player, seq, 0);
    }
    player->dodge_tick = srv->tick;
    return 1;
}


/* MOVE_SPEED: the player's own (permanent) speed is the orb's -- run with
 * energy left and a run animation -- not this tick's: temp_run and p_runblock
 * change a step's traversal (TEMP_MOVE_SPEED), not it. Flags a change. */
static void
player_move_speed_sync(struct ToriRSServerPlayer* player)
{
    int perm;
    int sent;

    assert(player);
    perm = (player->runanim != -1 && player->run_toggle && player->run_energy > 0) ? 2 : 1;
    /* 0 is a fresh login: the client starts at walk (1). */
    sent = player->move_speed_sent ? player->move_speed_sent : 1;
    if( perm != sent )
    {
        player->move_speed_sent = perm;
        player->masks |= TORIRSSERVER_PMASK_MOVE_SPEED;
    }
}

void
advance_player(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int max_tiles;

    assert(player);
    /* Publish the confrontation snapshot before this tick's movement —
     * `Player.processInteraction`'s first two lines. It is the tile a *player*
     * using the "Follow" op (OPPLAYER3/APPLAYER3) walks to, which is the one
     * place the reference reads it. NPC modes deliberately do not: see
     * `npc_walk_to_player`. */
    player->follow_x = player->last_step_x;
    player->follow_z = player->last_step_z;

    /* Running is a request, not a state: the toggle says the player wants to,
     * the energy says whether they can. Deciding it here rather than at the
     * move packet is what makes energy run out mid-walk. */
    /* `p_temprun` (torirs_server_ops_player.c) runs the route whatever the
     * toggle says: Player.ts:684, `else if (this.tempRun) moveSpeed = RUN`.
     * Ahead of both, Player.ts:682: a stance with no run animation (`runanim`
     * null) walks - toggle, energy and temporary run alike. Content gives a
     * walk-only stance that way: the swim set in Zebak's water (RSProx 4288,
     * `run=-1`), an agility walk. Without it a swimmer ran two tiles a tick. */
    if( player->runanim == -1 )
        player->running = 0;
    else
        player->running = (player->run_toggle && player->run_energy > 0) || player->temp_run;
    player_move_speed_sync(player);
    /* `p_runblock`: walk, and say why once, on the first route that would
     * have run. */
    if( player->running && srv->tick < player->run_block_until )
    {
        player->running = 0;
        /* An empty text blocks the run silently: a forced walk (the
         * Colosseum's walk-in, run orb on, 104/105 walked) says nothing. */
        if( !player->run_block_told && player_has_waypoints(player) )
        {
            player->run_block_told = 1;
            if( player->run_block_text[0] != '\0' )
                ToriRSServer_SendMessage(player, player->run_block_text);
        }
    }
    max_tiles = player->running ? 2 : 1;
    /* Player.ts:690: `if (!super.processMovement()) this.tempRun = 0` --
     * processMovement is false exactly when there is no route to step, so a
     * temporary run lasts while the player keeps moving and ends on the first
     * movement phase that finds nothing to walk. Decided on the route as the
     * phase found it, not on whether a step landed: a blocked step still
     * "processed movement". */
    if( !player_has_waypoints(player) )
        player->temp_run = 0;

    player->move_count = 0;
    player->steps_taken = 0;
    /* A dodge this tick (handle_move) was the tick's move. */
    if( player->dodge_tick == srv->tick )
        max_tiles = 0;
    {
        int from_x = player->x;
        int from_z = player->z;

        for( int i = 0; i < max_tiles; i++ )
        {
            int next_x;
            int next_z;
            int planned = player_plan_step(player, &next_x, &next_z);

            if( planned < 0 )
            {
                /* Keep player_take_step as the one place that records a
                 * collision stall's last_step snapshot. */
                player_take_step(player);
                break;
            }

            /*
             * The gunwale (docs/sailing_coverage.csv SAIL-45): a step that
             * would leave the vessel deck the player stands on stops the
             * route here. The pool land around a deck is cache-open ground,
             * so collision alone lets a route march off the boat into
             * coordinates that exist for no client; leaving a deck is a
             * deliberate act — a gangplank script, a disembark teleport —
             * never a walk step.
             *
             * The rectangle is the DECK-ZONE box (base + zones×8) — the same
             * rectangle the client homes actors by — NOT the map-instance
             * reservation, which is whole 64-tile squares and lets a rider
             * stroll fifty tiles of empty pool before falling off the world.
             */
            {
                struct ToriRSServerVessel* deck =
                    ToriRSServer_VesselAtTile(srv, player->x, player->z);

                if( deck )
                {
                    int deck_base_x = 0;
                    int deck_base_z = 0;
                    int zones_x = 0;
                    int zones_z = 0;

                    ToriRSServer_MapInstanceBase(deck->instance, &deck_base_x, &deck_base_z);
                    ToriRSServer_VesselDeckZones(deck, &zones_x, &zones_z);
                    /*
                     * The rail is the HULL's own rectangle, CENTRED in the
                     * zone box — the same centring the deck templates park
                     * their hulls with and the client's descent recenters by.
                     * The zone box was the old rail, and the templates carry
                     * walkable staging ground around the parked hull, so a
                     * rider could stroll off the planking onto "deck" that
                     * renders as the grass beside the boat — the user-visible
                     * "pathing on the boat is broken".
                     */
                    {
                        int hull_min_x =
                            deck_base_x + (zones_x * 8 - deck->size_x_tiles) / 2;
                        int hull_min_z =
                            deck_base_z + (zones_z * 8 - deck->size_z_tiles) / 2;

                        if( next_x < hull_min_x || next_x >= hull_min_x + deck->size_x_tiles ||
                            next_z < hull_min_z || next_z >= hull_min_z + deck->size_z_tiles )
                        {
                            steps_clear(player);
                            player->dest_x = -1;
                            player->dest_z = -1;
                            /* The route is abandoned, so the arrival block
                             * below never fires — take down the destination
                             * flag here or it sits on the shore tile until
                             * the next click. */
                            player->clear_map_flag = 1;
                            break;
                        }
                    }
                }
            }

            /* LostCity's walktrigger is one-shot and content re-arms it when
             * a policy remains active. Run it for each concrete tile, before
             * occupancy changes. A script vetoes with p_walk(coord), exactly
             * as the existing freeze scripts do. Re-plan afterwards because a
             * non-vetoing hook is also allowed to replace the route. */
            if( player->walktrigger >= 0 )
            {
                player->walkstep_coord =
                    ToriRSServer_CoordPack(player->level, next_x, next_z);
                ToriRSServer_ScriptsProcessWalktrigger(srv);
                player->walkstep_coord = 0;
                if( !player_has_waypoints(player) )
                    break;
            }

            int dir = player_take_step(player);
            if( dir < 0 )
                break;
            player->move_dirs[player->move_count++] = dir;
            player->steps_taken++;
            player->orientation = step_angle(dir);
        }

        /*
         * TORIRSSERVER_MOVE_TRACE=1 — the tiles this tick, and how the wire will
         * describe them.
         *
         * A running two-step turn can have a one-tile diagonal net displacement,
         * so v239 carries WALK geometry plus RUN traversal. RuneLite uses that
         * traversal to pathfind locally (method2600) and retain the corner tile;
         * the classic stream carries both directions directly.
         */
        if( getenv("TORIRSSERVER_MOVE_TRACE") && (player->steps_taken || from_x != player->x ||
                                             from_z != player->z) )
        {
            int net_x = player->x - from_x;
            int net_z = player->z - from_z;

            fprintf(stderr,
                    "move: %s from=%d,%d to=%d,%d steps=%d net=(%d,%d) %s wire=%s\n",
                    player->display_name, from_x, from_z, player->x, player->z,
                    player->steps_taken, net_x, net_z,
                    player->running ? "run" : "walk",
                    (net_x >= -1 && net_x <= 1 && net_z >= -1 && net_z <= 1)
                        ? ((net_x && net_z) ? "WALK(diagonal)" : "WALK")
                        : "RUN");
        }
    }

    /* Player.ts processMovement: `if (this.stepsTaken > 0) this.lastMovement
     * = World.currentTick + 1`. */
    if( player->steps_taken > 0 )
        player->last_movement = srv->tick + 1;

    if( !player_has_waypoints(player) && player->dest_x >= 0 )
    {
        /* Arrived (or never had a route that reached). Clear the map flag when
         * we actually walked somewhere this interaction; unreachable handling
         * is process_interaction's job. */
        if( player->steps_taken > 0 ||
            (player->x == player->dest_x && player->z == player->dest_z) )
        {
            player->clear_map_flag = 1;
            player->dest_x = -1;
            player->dest_z = -1;
        }
    }
}

/*
 * Fire the first floor-loc script bound to the tile on which movement ended.
 *
 * This intentionally runs once, after the whole walk/run update. A running
 * turn has two concrete steps, but an underfoot hazard is only entered when the
 * player finishes on it; firing between the two steps would make a one-tile
 * trap impossible to run across. Loc footprints can overlap, so walk the
 * scene's stable slot order and stop after the first script actually binds.
 */
static void
player_process_locstep(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    if( !player || player->steps_taken <= 0 )
        return;

    for( int slot = ToriRSServer_SceneLocNext(-1); slot >= 0; slot = ToriRSServer_SceneLocNext(slot) )
    {
        struct ToriRSServerSceneLoc* loc = ToriRSServer_SceneLoc(slot);
        int type;
        int result;

        if( !loc )
            break;
        if( !loc->active || loc->level != player->level || player->x < loc->x ||
            player->x >= loc->x + loc->size_x || player->z < loc->z ||
            player->z >= loc->z + loc->size_z )
            continue;

        type = ToriRSServer_LocResolveTransform(player, loc->loc_id);
        if( type < 0 )
            type = loc->loc_id;
        result = ToriRSServer_ScriptsRunTriggerOnLoc(
            srv, SS_TRIGGER_LOCSTEP, type, ToriRSServer_LocCategory(type), slot);
        if( result != TORIRSSERVER_TRIGGER_NONE )
            return;
    }
}

/*
 * Build one scene window at one zone origin, and replay everything durable
 * onto it.
 *
 * The instance check is here, in one place, rather than at each of the callers:
 * whether a scene is instanced is a property of *where* it is, and both the
 * login build and every re-centre want the same answer. Reading it from the
 * coordinate — rather than from a flag someone has to remember to set — is what
 * keeps the server's collision and the client's REBUILD_REGION descriptors from
 * disagreeing about which map the scene is.
 */
/*
 * Which reservation a window centred at this zone is a copy of, and which BUILD
 * of it.
 *
 * The handle alone is not enough: a reservation is reused in place — same slot,
 * same base — so re-entering an activity keeps the handle and the coordinates
 * while the zones underneath are refilled from a different square. Nothing in
 * the window moves, so `maybe_rebuild` sees no reason to re-centre and the
 * server's collision copy stays the PREVIOUS occupant's.
 *
 * Measured on the Theatre: `::tob 2` refilled reservation 1 from m51_69 and the
 * server's scene remained m49_68 — Xarpus's square — for the rest of the run,
 * so every `loc_find` in the Bloat room answered about the wrong room and its
 * central tank read as absent.
 *
 * The generation is bumped by every `ToriRSServer_MapInstanceBuild`, so
 * comparing it against the one the window was built from catches exactly that.
 */
static int
zone_centre_generation(
    int zone_x,
    int zone_z)
{
    int handle =
        ToriRSServer_MapInstanceFind(ToriRSServer_SceneOrigin(zone_x) + TORIRSSERVER_SCENE_TILES / 2,
                                     ToriRSServer_SceneOrigin(zone_z) + TORIRSSERVER_SCENE_TILES / 2);

    return handle ? ToriRSServer_MapInstanceGeneration(handle) : 0;
}

/* Every live hull's padding rule, onto whatever squares are loaded. */
static void
world_apply_deck_rules(struct ToriRSServer* srv)
{
    for( int i = 0; i < TORIRSSERVER_VESSEL_MAX; ++i )
    {
        const struct ToriRSServerVessel* vessel = &srv->vessels[i];
        int bx, bz, width, height, x0, z0, x1, z1;
        if( !vessel->in_use ||
            !ToriRSServer_MapInstanceBounds(vessel->instance, &bx, &bz, &width, &height) ||
            !ToriRSServer_VesselDeckWalkBounds(vessel, &x0, &z0, &x1, &z1) ) continue;
        ToriRSServer_SceneRestrictDeckWalk(bx, bz, width, height, x0, z0, x1, z1);
    }
}

/*
 * A map square just loaded into the collision store (torirs_server_scene.c),
 * built from the cache alone. Bring it up to what the world knows: the
 * ZoneMap's runtime loc changes inside it, the occupancy of whoever stands
 * there, and every hull's deck rule. Each is idempotent, so a square loading
 * while its neighbours already carry some of this costs time, not truth.
 */
static void
world_square_loaded(
    void* ctx,
    int x0,
    int z0,
    int x1,
    int z1)
{
    struct ToriRSServer* srv = (struct ToriRSServer*)ctx;
    struct WorldTileBox box = { x0, z0, x1, z1 };

    assert(srv);
    ToriRSServer_ZoneLocsForeach(srv, reapply_loc, &box);
    world_occupancy_restamp(srv);
    world_apply_deck_rules(srv);
}

/* The tick breakdown (TORIRS_SERVER_BREAKDOWN), defined with the tick below;
 * a window build reports its own cost through it. */
static int g_tick_bd_ms;
static FILE* g_tick_bd_out;
static int
tick_bd_on(void);
static uint64_t
tick_bd_now_us(void);

static void
world_window_scene_build(
    struct ToriRSServer* srv,
    struct ToriRSServerSceneWindow* window,
    int zone_x,
    int zone_z)
{
    struct ToriRSServerSceneWindow* bound = ToriRSServer_SceneBoundWindow();
    struct ToriRSServerMapInstanceWindow instance_window;
    int centre_x = ToriRSServer_SceneOrigin(zone_x) + TORIRSSERVER_SCENE_TILES / 2;
    int centre_z = ToriRSServer_SceneOrigin(zone_z) + TORIRSSERVER_SCENE_TILES / 2;

    ToriRSServer_SceneBindWindow(window);
    if( !srv->cache )
    {
        ToriRSServer_SceneBuildWithoutCache();
    }
    else if( ToriRSServer_MapInstanceFind(centre_x, centre_z) == 0 )
    {
        ToriRSServer_SceneBuild(srv->cache, zone_x, zone_z);
    }
    else
    {
        ToriRSServer_MapInstanceWindow(zone_x, zone_z, &instance_window);
        ToriRSServer_SceneBuildInstance(srv->cache, zone_x, zone_z, &instance_window);
    }
    /* Every square this view needed is loaded now, and each one that loaded
     * here has had the ZoneMap replayed onto it (world_square_loaded). */
    ToriRSServer_SceneBindWindow(bound);

    /* The entities' own collision, which the rebuilt map does not carry.
     * Occupancy broadcasts into every built window and adds are ORs, so
     * windows that already carry it are restamped idempotently. */
    world_occupancy_restamp(srv);
    /*
     * The roster follows the windows, and every build comes through here —
     * login, per-player re-centre, instance — which is why the sync hangs off
     * this rather than off each of their call sites.
     *
     * After the scene, not before: a spawn is placed against collision
     * (`npc_spawn` stamps occupancy), and standing one up against the scene it
     * is leaving would file it in the wrong zones.
     */
    world_static_npcs_sync(srv);
}

/*
 * Where a player's SCENE is anchored: their feet — unless those feet stand on
 * a vessel's deck instance.
 *
 * A rider's own coordinates are deck-instance tiles in the pool, hundreds of
 * squares off the real map, and a scene built there is the bare deck template
 * in a black void with the hull itself unreachable ~5000 tiles away. What the
 * rider's client must hold is the water the hull is ON, so their scene (and
 * wire origin, and rebuild margins) follows the same projection every other
 * observer already sees them through: the deck tile pushed through the hull
 * transform into root space. Their own wire COORDINATE stays the deck tile —
 * that is what the client's geometric view-membership keys on.
 *
 * Same projection as ToriRSServer_WorldRefreshObservation, computed on demand
 * because the rebuild decisions run before phase_info's refresh on the tick a
 * player boards.
 */
static void
player_scene_anchor(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int* out_x,
    int* out_z)
{
    struct ToriRSServerVessel* vessel =
        ToriRSServer_VesselAtTile(srv, player->x, player->z);

    if( vessel )
    {
        int fine_x = 0;
        int fine_z = 0;

        ToriRSServer_VesselDeckTileToRoot(vessel, player->x, player->z, &fine_x, &fine_z);
        *out_x = fine_x >> 7;
        *out_z = fine_z >> 7;
        return;
    }
    *out_x = player->x;
    *out_z = player->z;
}

void
ToriRSServer_PlayerSceneAnchor(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int* out_x,
    int* out_z)
{
    assert(srv);
    assert(player);
    assert(out_x);
    assert(out_z);
    player_scene_anchor(srv, player, out_x, out_z);
}

/*
 * The coordinate-space rule every cross-frame consumer follows: a tile inside
 * a vessel's DECK reservation projects through the hull transform into the
 * root frame (level becomes the hull's); any other tile is already root and
 * passes through unchanged. One implementation, used by the zone-event
 * emitters and the script measurement ops — a measurement mixing frames
 * (npc_range from a rider's deck coord to a shore npc) is meaningless until
 * both ends are in the same frame.
 */
void
ToriRSServer_RootTile(
    struct ToriRSServer* srv,
    int* x,
    int* z,
    int* level)
{
    struct ToriRSServerVessel* vessel;
    int fine_x;
    int fine_z;

    assert(srv);
    assert(x);
    assert(z);
    assert(level);
    vessel = ToriRSServer_VesselAtTile(srv, *x, *z);
    if( !vessel )
        return;
    ToriRSServer_VesselDeckTileToRoot(vessel, *x, *z, &fine_x, &fine_z);
    *x = fine_x >> 7;
    *z = fine_z >> 7;
    *level = vessel->level;
}

void
ToriRSServer_PlayerReachTile(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int other_x,
    int other_z,
    int* out_x,
    int* out_z)
{
    struct ToriRSServerVessel* deck;

    assert(srv);
    assert(player);
    assert(out_x);
    assert(out_z);

    *out_x = player->x;
    *out_z = player->z;
    deck = ToriRSServer_VesselAtTile(srv, player->x, player->z);
    if( !deck )
        return;
    if( ToriRSServer_VesselAtTile(srv, other_x, other_z) == deck )
        return;
    ToriRSServer_PlayerSceneAnchor(srv, player, out_x, out_z);
}

int
ToriRSServer_PlayerReachLevel(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int other_x,
    int other_z)
{
    struct ToriRSServerVessel* deck;

    assert(srv);
    assert(player);
    deck = ToriRSServer_VesselAtTile(srv, player->x, player->z);
    if( !deck )
        return player->level;
    if( ToriRSServer_VesselAtTile(srv, other_x, other_z) == deck )
        return player->level;
    /* Aboard, judged against the root: the rider's own level is a DECK plane
     * (the planking is authored at plane 1), incomparable with root levels —
     * the level their projected tile lives at is the HULL's. */
    return deck->level;
}

/*
 * Players holding scene-window pool index `index` (ToriRSServerPlayer.scene_window),
 * `except` aside. A scan rather than a count kept beside the pool: it runs
 * when a window is built or let go, not per tick, and it cannot drift.
 */
static int
world_window_holders(
    const struct ToriRSServer* srv,
    int index,
    const struct ToriRSServerPlayer* except)
{
    int holders = 0;

    for( int pid = 0; pid < TORIRSSERVER_PLAYER_MAX; pid++ )
    {
        const struct ToriRSServerPlayer* other = &srv->players[pid];

        if( other != except && other->active && other->scene_window == index )
            holders++;
    }
    return holders;
}

/* Let go of the player's window, releasing it if nobody else holds it. */
static void
world_player_window_drop(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    int const index = player->scene_window;

    player->scene_window = 0;
    if( index > 0 && world_window_holders(srv, index, player) == 0 )
        ToriRSServer_SceneWindowRelease(ToriRSServer_SceneWindowPeek(index));
}

/* Build (or re-centre) one PLAYER's window on where they stand — or, for a
 * rider, on the hull under them (see player_scene_anchor) — moving their wire
 * origin with it. */
static void
world_player_scene_build(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    int anchor_x;
    int anchor_z;
    int const bd_on = tick_bd_on();
    uint64_t const bd_t0 = bd_on ? tick_bd_now_us() : 0;

    player_scene_anchor(srv, player, &anchor_x, &anchor_z);
    player->zone_x = anchor_x >> 3;
    player->zone_z = anchor_z >> 3;
    /* Attempted, not necessarily built: cacheless the window stays unbuilt,
     * and maybe_rebuild's skip test must key off the attempt or it re-builds
     * every tick. See scene_build_attempted in torirs_server.h. */
    player->scene_build_attempted = 1;

    /* The window is only an origin and the squares it holds (the collision
     * store is shared), so each player keeps their own. */
    player->scene_window = 1 + player->pid;
    world_window_scene_build(srv, ToriRSServer_PlayerSceneWindow(player), player->zone_x,
                             player->zone_z);
    player->scene_built_generation = zone_centre_generation(player->zone_x, player->zone_z);
    /* TORIRS_SERVER_BREAKDOWN: a window build reads and collides every map
     * square it does not hold yet, inside whichever tick phase moved the
     * player (maybe_rebuild); the line names that cost apart from the
     * phase's own. */
    if( bd_on )
    {
        uint64_t const us = tick_bd_now_us() - bd_t0;

        if( us >= (uint64_t)g_tick_bd_ms * 1000u )
            fprintf(g_tick_bd_out,
                    "server_scene_build: tick %d pid %d zone %d,%d %.2f ms\n",
                    srv->tick, player->pid, player->zone_x, player->zone_z, us / 1000.0);
    }
}

void
ToriRSServer_WorldSceneRebuild(struct ToriRSServer* srv)
{
    srv->scene_built_generation = zone_centre_generation(srv->zone_x, srv->zone_z);
    world_window_scene_build(srv, ToriRSServer_SceneWindowRoot(), srv->zone_x, srv->zone_z);
}

/*
 * An instance has just been assembled: show it to whoever is standing in it.
 *
 * Nothing happens for the ordinary case, which is content building a house
 * *before* teleporting anyone into it — the teleport rebuilds the scene anyway.
 * This is for the other case, which construction needs: adding a room to a house
 * the player is already inside. The zones changed under them, so their collision
 * and their client's scene are both stale, and only a rebuild fixes it.
 */
void
ToriRSServer_WorldMapInstanceBuilt(
    struct ToriRSServer* srv,
    int handle)
{
    int vessel_instance = 0;
    for( int i = 0; i < TORIRSSERVER_VESSEL_MAX; ++i )
        if( srv->vessels[i].in_use && srv->vessels[i].instance == handle )
            vessel_instance = 1;
    /*
     * A vessel's deck gets its collision pinned in the vessel's own window.
     *
     * Every other instance is served by its occupants' windows — you stand in
     * the house, your window sits on the house. A deck is the one instance
     * whose occupants' windows are deliberately ELSEWHERE (under the hull,
     * see player_scene_anchor), so without this window a rider's own steps
     * would resolve against nothing and every walk request would be refused.
     */
    for( int i = 0; i < TORIRSSERVER_VESSEL_MAX; i++ )
    {
        struct ToriRSServerVessel* vessel = &srv->vessels[i];
        int base_x = 0;
        int base_z = 0;
        int width = 0;
        int height = 0;

        /* Adjacent pool reservations share scene windows. Rebuild every deck
         * window when a boat is assembled so its new template and walk mask
         * cannot disagree with an older overlapping window. */
        if( !vessel_instance || !vessel->in_use || vessel->deck_window == 0 )
            continue;
        if( !ToriRSServer_MapInstanceBounds(vessel->instance, &base_x, &base_z, &width,
                                            &height) )
            continue;
        world_window_scene_build(srv, ToriRSServer_SceneWindowByIndex(vessel->deck_window),
                                 (base_x + width / 2) >> 3, (base_z + height / 2) >> 3);
    }

    for( int i = 0; i < srv->player_count; i++ )
    {
        struct ToriRSServerPlayer* player = &srv->players[i];

        if( !player->active )
            continue;
        if( ToriRSServer_MapInstanceFind(player->x, player->z) != handle )
            continue;
        /* Each occupant's own window, not a shared one: the zones changed
         * under them, so their collision and their client's scene are both
         * stale. */
        world_player_scene_build(srv, player);
        player->rebuild_pending = 1;
        player->place_dirty = 1;
        /* Same reason as maybe_rebuild: the client's scene is being replaced, so
         * it holds no zones and phase 10 re-states each one. */
        ToriRSServer_ZonePlayerReset(player);
        player->move_count = 0;
    }
    /* A first build may have upgraded the active player from the root binding
     * to their own window — refresh the binding. */
    ToriRSServer_WorldSetActive(srv, srv->active_player);
}

int
ToriRSServer_WorldMapInstanceFree(
    struct ToriRSServer* srv,
    int handle)
{
    /* A deck has a stronger owner than the generic pool. Every release path
     * must remove that hull and evacuate its riders before giving tiles back. */
    for( int i = 0; i < TORIRSSERVER_VESSEL_MAX; ++i )
        if( srv->vessels[i].in_use && srv->vessels[i].instance == handle )
            return ToriRSServer_VesselFree(srv, srv->vessels[i].index);
    int x;
    int z;
    int width;
    int height;

    if( !ToriRSServer_MapInstanceBounds(handle, &x, &z, &width, &height) )
        return 0;

    ToriRSServer_ZoneLocsClearRect(srv, x, z, width, height);
    /* A timed revert is durable state too. If one survives the release it can
     * mutate the next tenant's freshly built scene several ticks later. */
    for( int i = 0; i < TORIRSSERVER_LOC_REVERT_MAX; i++ )
    {
        struct ToriRSServerLocRevert* entry = &srv->loc_reverts[i];

        if( entry->active && entry->x >= x && entry->x < x + width && entry->z >= z &&
            entry->z < z + height )
            entry->active = 0;
    }
    /*
     * A released square has no owner that can collect its floor objects, and
     * the pool can immediately hand those coordinates to another encounter.
     * Keep this in the world-level release rather than the script opcode so
     * the disconnect fallback and every future caller get the same teardown.
     * Map spawns are not cloned into instance-pool coordinates, but clearing
     * their respawn latch as well makes an accidental one unable to reappear
     * in the next tenant's room.
     */
    for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
    {
        struct ToriRSServerGroundObj* obj = &srv->ground[i];

        if( !obj->active || obj->x < x || obj->x >= x + width || obj->z < z ||
            obj->z >= z + height )
            continue;
        ToriRSServer_WorldGroundTake(srv, i);
        obj->respawn_tick = -1;
    }
    /*
     * And its npcs, for the same reason and with the bigger blast radius.
     *
     * Everything above releases something the next tenant would inherit
     * silently; a surviving npc is one it inherits VISIBLY. The pool re-issues
     * these coordinates immediately, so the boss of the room somebody just
     * left is standing in — and attacking inside — the room somebody just
     * built. Measured: `::toa 5` then `::toa 9` put Kephri in Ba-Ba's arena,
     * and `::toa 7` then `::toa 10` put Akkha in the Wardens'.
     *
     * The Theatre never showed it because every ToB boss `npc_del`s itself as
     * it dies, so its rooms are empty by the time they are freed. That is a
     * property of how that raid ends its rooms, not a guarantee the pool can
     * rely on: a room left early, a wipe, or a debugproc frees a room with its
     * boss alive. So the release owns it.
     *
     * All four levels, deliberately — an instance is a whole square-column and
     * three ToA rooms live on plane 1.
     */
    for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[i];

        if( !npc->active || npc->x < x || npc->x >= x + width || npc->z < z ||
            npc->z >= z + height )
            continue;
        ToriRSServer_WorldNpcFree(srv, i);
    }
    return ToriRSServer_MapInstanceFree(srv->cache, handle);
}

/*
 * A copy's own people: the static spawns of the squares an instance was copied
 * from, each on the copy's tile for its source tile (`map_instance_spawnnpcs`).
 *
 * Not the roster's: they carry no `static_spawn`, so the window sync never
 * retires them, and they go with the instance's release like every npc in it
 * (ToriRSServer_WorldMapInstanceFree). Their config's own movement applies --
 * a shopkeeper stands, a man wanders round his copied spawn tile.
 */
int
ToriRSServer_WorldMapInstanceSpawnNpcs(
    struct ToriRSServer* srv,
    int handle)
{
    int count = 0;
    const struct ToriRSServerMapNpcSpawn* spawns = ToriRSServer_ContentNpcSpawns(&count);
    int x0;
    int z0;
    int x1;
    int z1;
    int stood = 0;

    assert(srv);
    if( !spawns || count <= 0 || !ToriRSServer_MapInstanceSourceBounds(handle, &x0, &z0, &x1, &z1) )
        return 0;
    for( int i = 0; i < count; i++ )
    {
        const struct ToriRSServerMapNpcSpawn* spawn = &spawns[i];
        int level;
        int x;
        int z;

        if( spawn->x < x0 || spawn->x > x1 || spawn->z < z0 || spawn->z > z1 )
            continue;
        if( !ToriRSServer_MapInstanceDestTile(handle, spawn->level, spawn->x, spawn->z, &level, &x,
                                              &z) )
            continue;
        if( npc_spawn(srv, spawn->npc_id, x, z, level) >= 0 )
            stood++;
    }
    return stood;
}

/*
 * Re-centre a player's scene window when they near its edge.
 *
 * The client holds a 104x104 scene based at (zone - 6) * 8. Once a player is
 * within 16 tiles of an edge their scene has to be rebuilt around them. The
 * client shifts every kept entity/camera by the base-tile delta
 * (App_WorldRebuildShift / deob method3310) — this is not a teleport. LostCity
 * BuildArea.rebuildNormal sends REBUILD_NORMAL without setting player.tele;
 * place_dirty stays off so PLAYER_INFO can keep walk/run bits and mid-tile
 * interpolation survives.
 *
 * **Per player, per window.** The scene used to be the world's one window and
 * re-centring it re-centred it for everybody, which made the one build area a
 * genuine multiplayer limit: two players more than ~70 tiles apart pulled the
 * origin back and forth and rebuilt each other's scene every tick. Every
 * player now owns a window (`ToriRSServer_PlayerSceneWindow`) with its own
 * origin (`player->zone_x`), only the player who crossed their own margin is
 * rebuilt, and nobody else's wire origin moves — so nobody else is told
 * anything. The world's root window (`srv->zone_x`) stays anchored at the home
 * zone for world logic that acts with no player in hand.
 */
void
maybe_rebuild(struct ToriRSServer* srv)
{
    int edge = TORIRSSERVER_SCENE_TILES - TORIRSSERVER_REBUILD_MARGIN;
    int rebuilt = 0;

    /*
     * A reservation rebuilt UNDER the root window is a new map at the same
     * address. Nothing moves the root, so only its contents can go stale;
     * rebuild in place (the rebuild re-stamps srv->scene_built_generation).
     */
    if( zone_centre_generation(srv->zone_x, srv->zone_z) != srv->scene_built_generation )
        ToriRSServer_WorldSceneRebuild(srv);

    for( int i = 0; i < srv->player_count; i++ )
    {
        struct ToriRSServerPlayer* player = &srv->players[i];
        int anchor_x;
        int anchor_z;
        int local_x;
        int local_z;

        if( !player->active )
            continue;
        /* A rider's margins are measured where their SCENE is — under the
         * hull — not where their deck-tile feet are (player_scene_anchor).
         * This is also what keeps the hull's water inside SOME window while
         * it sails: the rider's window chases it. */
        player_scene_anchor(srv, player, &anchor_x, &anchor_z);
        local_x = anchor_x - ToriRSServer_SceneOrigin(player->zone_x);
        local_z = anchor_z - ToriRSServer_SceneOrigin(player->zone_z);
        /* The attempt flag, NOT the window's built bit: cacheless builds are a
         * documented fallback (no collision, window stays unbuilt), so keying
         * the skip off "built" re-attempted the build — and reset every
         * player's zones — every tick, forever. The margins alone decide a
         * re-centre once a placement exists. */
        {
            /*
             * A DIFFERENT INSTANCE IS A DIFFERENT MAP, even at the same
             * window.
             *
             * The window is 104 tiles and an instance square is 64, so a
             * teleport from one reservation to a neighbouring one can land
             * well inside the margins and move the window not at all. The
             * window then stays centred on the square the player LEFT — which
             * content has usually just released — and the next build at that
             * stale centre answers "not instanced" and builds the pool's empty
             * land instead: a scene with no locs at all, and a `loc_find` in
             * the new room that reports the room is missing.
             *
             * Measured on the Theatre, walking room 3 -> room 4: the Nylocas
             * square and Sotetseg's are both inside one window, so the
             * Sotetseg chamber built as "scene built at zone 803,14 — 0 locs"
             * and its exit passage could not be found on any plane. The
             * generation check in phase_client_out sees the change but
             * rebuilds at the stale centre, so it cannot repair this on its
             * own.
             *
             * Zones are 8 tiles and squares are 64, both aligned, so the
             * re-centre below puts the window's centre tile back inside the
             * player's own square and the condition cannot re-trigger against
             * itself.
             *
             * The generation half of the test catches the other stale case: a
             * reservation rebuilt IN PLACE under an unmoved window — same
             * handle, same base, new zones (see zone_centre_generation).
             */
            int window_handle = ToriRSServer_MapInstanceFind(
                ToriRSServer_SceneOrigin(player->zone_x) + TORIRSSERVER_SCENE_TILES / 2,
                ToriRSServer_SceneOrigin(player->zone_z) + TORIRSSERVER_SCENE_TILES / 2);

            if( player->scene_build_attempted &&
                local_x >= TORIRSSERVER_REBUILD_MARGIN && local_x < edge &&
                local_z >= TORIRSSERVER_REBUILD_MARGIN && local_z < edge &&
                ToriRSServer_MapInstanceFind(anchor_x, anchor_z) == window_handle &&
                zone_centre_generation(player->zone_x, player->zone_z) ==
                    player->scene_built_generation )
                continue;
        }

        /*
         * The server's collision window moves with this client's scene, and a
         * build re-reads the cache — the durable loc record and the entity
         * occupancy are replayed inside world_window_scene_build, which is
         * what puts collision back where the clients believe it is.
         */
        world_player_scene_build(srv, player);
        player->rebuild_pending = 1;
        /* No place_dirty: edge rebuild is not a teleport. Login / P_TELEPORT /
         * plane change / instance room-add still set it where absolute place
         * is required. */
        /* REBUILD_NORMAL resets the client's scene to the cache's version, which
         * un-opens every door it had been told about and drops every obj. So the
         * client is treated as holding no zones at all and phase 10 re-sends
         * each one in full. Cleared here, where the rebuild is *decided*, rather
         * than where it is sent: phase 10 is where the zones go out, so clearing
         * at send time would be a tick late. */
        ToriRSServer_ZonePlayerReset(player);
        /* Tracked npcs and players deliberately survive: the client shifts
         * every kept entity by the base-tile delta when it rebuilds
         * (App_WorldRebuildShift), so their slots stay valid. Dropping and
         * re-adding them would instead re-spawn into slots the client still
         * holds. */
        rebuilt = 1;
    }

    /* A first build upgrades the active player from the root binding to their
     * own window — refresh the binding. */
    if( rebuilt )
        ToriRSServer_WorldSetActive(srv, srv->active_player);
}

/*
 * A player-scoped map view which does not move the player.
 *
 * REBUILD_NORMAL normally derives its centre from this player's own scene
 * window origin. Scrying is different: only the viewer loads a remote
 * normal-world scene, while their entity, collision (their own window,
 * unmoved), zone triggers and every other player remain in the POH instance. The arbitrary-centre rebuild therefore goes
 * straight to this client and the authoritative world is left untouched.
 *
 * Scene-local output is withheld in phase_client_out for the lifetime of the
 * view. The deadline is an engine fail-safe, not gameplay policy: content still
 * calls REMOTE_VIEW_END at its chosen end, while a cancelled script or missed
 * modal close cannot strand the client in the remote scene forever.
 */
void
ToriRSServer_WorldRemoteViewStart(
    struct ToriRSServerPlayer* player,
    int x,
    int z,
    int level,
    int ticks)
{
    struct ToriRSServer* srv;

    assert(player);
    if( !player->active )
        return;
    srv = player->world;
    if( !srv )
        return;

    if( player->remote_view_active )
        ToriRSServer_WorldRemoteViewEnd(player);

    player->remote_view_active = 1;
    player->remote_view_until = srv->tick + (ticks > 0 ? ticks : 1);
    player->remote_view_saved_action_locked = player->action_locked;
    player->action_locked = 1;
    ToriRSServer_WorldInteractionClearAt(player);
    player->waypoint_index = -1;
    player->dest_x = -1;
    player->dest_z = -1;

    ToriRSServer_SendRebuildNormalAt(player, x >> 3, z >> 3);
    if( srv->verbose )
        fprintf(stderr,
                "torirsserver: remote view start at %d,%d,%d until tick %d (player remains %d,%d,%d)\n",
                x, z, level, player->remote_view_until, player->x, player->z,
                player->level);
}

void
ToriRSServer_WorldRemoteViewEnd(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv;

    assert(player);
    if( !player->remote_view_active )
        return;
    srv = player->world;

    player->remote_view_active = 0;
    player->remote_view_until = 0;
    player->action_locked = player->remote_view_saved_action_locked;
    player->remote_view_saved_action_locked = 0;

    /* The next client-out phase restores the player's real normal/instance
     * scene and places the local actor absolutely inside it. Resetting the
     * zone window makes every dynamic POH loc replay after that rebuild. */
    player->rebuild_pending = 1;
    player->place_dirty = 1;
    ToriRSServer_ZonePlayerReset(player);
    ToriRSServer_SendCamReset(player);

    if( srv && srv->verbose )
        fprintf(stderr, "torirsserver: remote view end; restoring player scene at %d,%d,%d\n",
                player->x, player->z, player->level);
}

/* ------------------------------------------------------------------ */
/* NPCs                                                                */
/* ------------------------------------------------------------------ */

static void
npc_teleport(
    struct ToriRSServerNpc* npc,
    int x,
    int z,
    int level,
    int allow_glide)
{
    int dx;
    int dz;
    int glide;

    assert(npc);

    dx = x - npc->x;
    dz = z - npc->z;
    /*
     * Two tiles or less on one floor GLIDES: Jagex sends it with the jump bit
     * down, and the rev-239 client queues the tile as a walk step on the same
     * npc (class86.method2949 -> method3501 with MoveSpeed 1), keeping its
     * animation and facing. RSProx: 53,998 of 54,043 jump-clear npc teleports
     * move one or two tiles (ToA's waves, Ba-Ba's boulders, the jugs, the
     * orbs, Nylocas, Bloat), and 883 of 900 jumps move more than eight. A
     * remove and re-add is a new npc to this client, so each tick a wave or
     * boulder snapped onto its tile and restarted its animation.
     *
     * Written as the steps the tracked section can carry, the rule the player
     * encoder uses for a short `p_teleport` (`tele_glide`), and only when the
     * npc has not stepped already this tick. Further, or across floors, it
     * stays a jump: removed and re-added on the tile.
     */
    glide = allow_glide && level == npc->level && (dx != 0 || dz != 0) && abs(dx) <= 2 &&
            abs(dz) <= 2 && npc->step_dir < 0 && !npc->tele;
    npc_set_occupancy(npc, 0);
    if( glide )
    {
        int first_x = dx < 0 ? -1 : (dx > 0 ? 1 : 0);
        int first_z = dz < 0 ? -1 : (dz > 0 ? 1 : 0);
        int first = ToriRSServer_StepDirection(first_x, first_z);

        npc->step_dir = first;
        npc->face_dir = first;
        npc->last_step_x = npc->x;
        npc->last_step_z = npc->z;
        if( dx != first_x || dz != first_z )
        {
            int second = ToriRSServer_StepDirection(dx - first_x, dz - first_z);

            npc->run_dir = second;
            npc->face_dir = second;
            npc->last_step_x = npc->x + first_x;
            npc->last_step_z = npc->z + first_z;
        }
        npc->step_crawl = 0;
    }
    npc->x = x;
    npc->z = z;
    npc->level = level;
    npc_set_occupancy(npc, 1);
    npc_clear_waypoints(npc);
    if( glide )
        return;
    /* The reference seeds the same pair, so the npc faces away from the tile it
     * would have stepped from rather than holding the heading it arrived with. */
    npc->last_step_x = npc->x - 1;
    npc->last_step_z = npc->z;
    npc->step_dir = -1;
    npc->run_dir = -1;
    npc->tele = 1;
}

void
ToriRSServer_WorldNpcTeleport(
    struct ToriRSServerNpc* npc,
    int x,
    int z,
    int level)
{
    npc_teleport(npc, x, z, level, 1);
}

void
ToriRSServer_WorldNpcJump(
    struct ToriRSServerNpc* npc,
    int x,
    int z,
    int level)
{
    npc_teleport(npc, x, z, level, 0);
}

void
ToriRSServer_WorldNpcSlide(
    struct ToriRSServerNpc* npc,
    int x,
    int z,
    int level)
{
    npc_teleport(npc, x, z, level, 0);
    npc->tele_slide = 1;
}

void
ToriRSServer_WorldNpcQueueWaypoint(
    struct ToriRSServerNpc* npc,
    int x,
    int z)
{
    assert(npc);
    npc_queue_waypoint(npc, x, z);
    npc->waypoint_scripted = 1;
}

/*
 * What this npc does when nothing is being done to it — see the header for why
 * it is one function and not three copies of the same three lines.
 *
 * Reads the npc rather than the def because `wander_radius` is per-npc: a
 * `nomove` record zeroes it at spawn, and an npc whose radius was taken away
 * must not come back a wanderer.
 */
int
ToriRSServer_WorldNpcDefaultMode(const struct ToriRSServerNpc* npc)
{
    const struct ToriRSServerNpcDef* def;
    int mode;

    assert(npc);
    def = npc->def ? npc->def : ToriRSServer_ContentNpcDefault();
    /*
     * Wander is the *default*, not the absence of a mode — see the field's
     * comment. An npc with no radius starts on `none`.
     *
     * A content `defaultmode=` outranks both, and patrol is why it exists:
     * Hans walks a fixed ring round the castle grounds, which is a route, not a
     * radius. Expressing him as a wanderer (which is what this tree did) puts
     * him somewhere random in a hundred tiles and makes the greeter outside the
     * castle the hardest npc in Lumbridge to find.
     */
    mode = npc->wander_radius > 0 ? TORIRSSERVER_NPCMODE_WANDER : TORIRSSERVER_NPCMODE_NONE;
    /*
     * `defaultmode_stated`, not `defaultmode != NONE`. `TORIRSSERVER_NPCMODE_NONE`
     * is zero, so the old test could never be true for `defaultmode=none` and
     * every one of those lines in the content tree was a no-op — see the
     * field's comment for what that cost.
     */
    if( def->defaultmode_stated )
        mode = def->defaultmode;
    if( def->patrol_count > 0 )
        mode = TORIRSSERVER_NPCMODE_PATROL;
    return mode;
}

int
npc_spawn(
    struct ToriRSServer* srv,
    int type,
    int x,
    int z,
    int level)
{
    const struct ToriRSServerNpcDef* def;

    /*
     * NPC_INFO's nearby-entity index is not the cache id namespace. Revision
     * 239 uses a 16-bit per-client index and a 14-bit initial type. A type
     * above 0x3fff is installed through the same packet's mask-0x1 p2Alt3
     * transformation update. Reject only the reserved 0xffff value that the
     * transformation block spells as "none" -- the wire's limit, since
     * osrs243's derived revisions with wide npc ids write it in four bytes
     * (ToriRSServerWire.npc_type_max).
     */
    if( type < 0 || type > (srv->wire ? srv->wire : ToriRSServer_WireDefault())->npc_type_max )
    {
        fprintf(
            stderr,
            "torirsserver: npc type %d exceeds the NPC config id wire range; not spawned\n",
            type);
        return -1;
    }

    /* Content first, engine defaults second. A spawn is allowed to name an npc
     * no config block describes — it gets 10 hitpoints and unarmed animations,
     * which is enough to be a target rather than a crash. */
    def = ToriRSServer_ContentNpc(type);
    if( !def )
        def = ToriRSServer_ContentNpcDefault();

    for( int slot = 0; slot < TORIRSSERVER_NPC_MAX; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        if( npc->active || npc->pending_free )
            continue;
        /*
         * Unfile the previous occupant before taking its slot — torirs_server_zone.h
         * asks the pool allocators to do exactly this, and this is the pool
         * allocator.
         *
         * A slot freed and handed out again inside one tick used to be a live
         * hazard here: the ZoneMap would still hold the slot number under the
         * old zone, and a client subscribed to that zone would be holding the
         * *new* npc under the old one's position — and separately, NPC_INFO
         * could splice the new npc's data (including a same-tick hit) onto a
         * client's already-tracked entity for that slot, since nothing on the
         * wire lets a client tell "different npc now" from "same npc,
         * continuing" (confirmed against the real client's own NPC_INFO
         * decoder — see docs/torirs_server_npc_slot_reap.md).
         *
         * The loop's `npc->pending_free` check above is what actually closes
         * that: a slot freed via `ToriRSServer_WorldNpcFree` cannot reach this
         * point until `ToriRSServer_WorldNpcReap` has run, which happens once
         * per tick, after every player's NPC_INFO already went out — so by
         * the time a slot is reused, no client can still be resolving it as
         * the old npc. The refile call below is now defense in depth rather
         * than the fix, kept because it is cheap and because every other free
         * site not routed through `ToriRSServer_WorldNpcFree` (there should be
         * none — see the doc) would otherwise leave the ZoneMap stale too.
         */
        ToriRSServer_ZoneNpcRefile(srv, slot);
        uint16_t generation = (uint16_t)(npc->generation + 1u);

        if( generation == 0 )
            generation = 1;
        memset(npc, 0, sizeof(*npc));
        /* The death handoffs live on the world, so the memset cannot clear
         * them; a previous life's rows would otherwise hold this one's reap. */
        ToriRSServer_CombatDeathHandoffDrop(srv, slot);
        npc->generation = generation;
        /* A new life: its death has not been shown yet (`death_seq_tick < 0`
         * is "the phase-cleanup stamp has not run", which the memset's 0 is
         * not). The respawn reset in torirs_server_combat.c says the same; a
         * first life from here never got it, so `ToriRSServer_WorldNpcFree`'s
         * hold for the death animation read 0 and never held, and the stamp
         * never ran for any script-spawned npc. */
        npc->death_seq_tick = -1;
        npc->active = 1;
        npc->type = type;
        /* The form every timed `npc_changetype` unwinds to. Set here and
         * nowhere else — see the field. */
        npc->spawn_type = type;
        npc->x = x;
        npc->z = z;
        npc->level = level;
        npc->spawn_x = x;
        npc->spawn_z = z;
        npc->spawn_level = level;
        /* Before the roam stagger below, which is its first draw. */
        npc_random_seed(srv, npc);
        /* Projected now, not left to the memset.
         * `ToriRSServer_WorldRefreshObservation` overwrites these at the top of
         * every tick's info phase, but an encoder reached before the first of
         * those — which is every selftest that builds a world and encodes
         * without ticking — would otherwise read 0,0 and place the npc that
         * far from whoever is watching. Content can and does spawn straight
         * onto a deck, so this is the real projection rather than a copy of
         * x/z. */
        ToriRSServer_WorldNpcRefreshObservation(srv, npc);
        npc->face_dir = def->facing >= 0 ? def->facing : TORIRSSERVER_FACE_SOUTH;
        npc->def = def;
        npc->wander_radius = def->nomove ? 0 : def->wanderrange;
        {
            /* The ungated row: a nameless multinpc instance still has a
             * footprint and still has to obey its turnspeed. */
            const struct ToriRSServerNpcInfo* info = ToriRSServer_NpcInfoRecord(type);
            npc->size = (info && info->size > 0) ? info->size : 1;
            static int dbg_zuk_size = -1;
            if( dbg_zuk_size < 0 )
                dbg_zuk_size = getenv("DBG_ZUK_SIZE") != NULL;
            if( dbg_zuk_size )
                fprintf(stderr, "DBG spawn type=%d x=%d z=%d info=%p info_size=%d npc_size=%d\n",
                        type, x, z, (void*)info, info ? info->size : -1, npc->size);
            /*
             * NPC_INFO measures view range to the footprint, and the ZoneMap's
             * zone pre-reject pads by TORIRSSERVER_NPC_SIZE_MAX to match. An npc
             * past that pad can be dropped from the candidate set while its
             * body is in plain view — the same class of disappearance the
             * footprint measure exists to fix, so it says so rather than
             * waiting to be rediscovered from a screenshot.
             */
            if( npc->size > TORIRSSERVER_NPC_SIZE_MAX )
                fprintf(stderr,
                        "torirsserver: npc type %d is size %d, above TORIRSSERVER_NPC_SIZE_MAX (%d) — "
                        "it can leave view early on its east/north sides; raise the "
                        "constant\n",
                        type, npc->size, TORIRSSERVER_NPC_SIZE_MAX);
            /* The server overlay wins when it states one, because the cache
             * the server booted from is not necessarily the cache the client
             * did. Unstated (-1) defers to the record. */
            npc->turnspeed = def->turnspeed >= 0 ? def->turnspeed
                                                 : (info ? info->turnspeed : 32);
        }
        npc->blockwalk = def->blockwalk;
        npc->passthru = 0;
        npc->blocksight = def->blocksight;
        /* `timer=<ticks>` arms the type's `[ai_timer]` at spawn. The hook is
         * resolved by type when it fires, so a changetype picks up the new
         * type's — which is exactly what Troll Stronghold's sleeping prison
         * guards need, each pair swapping between the awake and asleep record
         * from inside its own timer. */
        npc->timer_interval = def->timer > 0 ? def->timer : 0;
        npc->timer_clock = 0;
        npc->last_step_x = x - 1;
        npc->last_step_z = z;
        npc->follow_x = npc->last_step_x;
        npc->follow_z = npc->last_step_z;
        npc->waypoint_index = -1;
        npc->stuck_counter = 0;
        ToriRSServer_NpcResetDefaults(npc);
        npc->patrol_index = 0;
        npc->patrol_pause = 0;
        ToriRSServer_WorldNpcRoamStagger(srv, npc);
        npc->step_dir = -1;
        npc->run_dir = -1;
        npc->face_entity = -1;
        /* Explicit, because the memset above makes it 0 and 0 is a *sequence
         * id*: a fresh npc would arrive holding an incumbent animation the
         * priority gate has to beat. */
        npc->anim_id = -1;

        npc->base_hitpoints = def->hitpoints > 0 ? def->hitpoints : 1;
        npc->hitpoints = npc->base_hitpoints;
        npc->max_hitpoints = npc->base_hitpoints;
        /* Explicit, because the memset above makes it 0 and 0 is
         * TORIRSSERVER_HUNT_NONE: every aggressive npc in the world would spawn
         * passive. See the field. */
        npc->huntmode = def->huntmode;
        npc->combat_target = -1;
        /* Explicit for the same reason as `combat_target` beside it: the memset
         * above makes it 0, and 0 is npc slot zero. */
        npc->combat_target_npc = -1;
        npc->death_tick = -1;
        npc->respawn_tick = -1;
        /* Explicit, because the memset above makes it 0 and 0 is a *tick*:
         * every npc in the world would vanish on the first pass. */
        npc->despawn_tick = -1;
        /* Explicit, because the memset above makes it 0 and 0 is a valid
         * roster index: every script-created npc would claim spawn 0 and be
         * retired the first time the window moved past it. The roster sync
         * overwrites this immediately after the call that is its own. */
        npc->static_spawn = -1;
        /* Phase 3 runs `[ai_spawn]` on the next tick — see the field. */
        npc->spawn_pending = 1;

        /*
         * Animations are content's, all three, with no engine fallback.
         *
         * There was one: a convention that built a sequence name out of the
         * npc's *display name* (`"Goblin"` -> `goblin_attack`) and asked the
         * cache for it. It is gone. The engine naming content is the thing this
         * server is organised against, and this particular instance was also
         * wrong often — the cache has no `man_attack`, `woman_attack`,
         * `guard_attack` or `duck_attack`, so the convention answered -1 for
         * every human and every duck while looking authoritative for goblins.
         *
         * An npc nothing describes inherits the `[default]` block instead
         * (general/configs/npc_default.npc), which is a content file an author
         * can read and change.
         */
        npc->attack_seq = def->attack_anim;
        npc->block_seq = def->defend_anim;
        npc->death_seq = def->death_anim;
        npc->defend_proj_tick = -1;
        /* Beside the animation each one belongs to, from the same record and on
         * the same line, because they are one event. */
        npc->attack_sound = def->attack_sound;
        npc->block_sound = def->defend_sound;
        npc->death_sound = def->death_sound;

        npc_set_occupancy(npc, 1);

        /* The per-tick phases walk to this rather than to TORIRSSERVER_NPC_MAX,
         * which is a memory ceiling now and not the roster. */
        if( slot >= srv->npc_slot_max )
            srv->npc_slot_max = slot + 1;
        ToriRSServer_TicklogNpcSpawn(srv, slot);
        return slot;
    }

    {
        int active = 0;

        for( int slot = 0; slot < TORIRSSERVER_NPC_MAX; slot++ )
        {
            if( srv->npcs[slot].active )
                active++;
        }
        fprintf(stderr,
                "torirsserver: no free npc slot for type %d at %d,%d (active=%d/%d slot_max=%d)\n",
                type, x, z, active, TORIRSSERVER_NPC_MAX, srv->npc_slot_max);
    }
    return -1;
}

/*
 * The despawn choke point. See docs/torirs_server_npc_slot_reap.md and the note
 * ahead of the `pending_free` check in `npc_spawn` above for why this exists
 * rather than every despawn site just writing `npc->active = 0` itself.
 *
 * `active` still clears immediately — deliberately. Same-tick game logic
 * (`npc_find`, `huntall`, `npc_hastarget`, combat target resolution, ...)
 * has to keep seeing this npc as gone the instant it dies; that half of the
 * contract is unchanged. What's deferred is only the slot's ELIGIBILITY for
 * `npc_spawn`'s free-slot scan: freeing it is recorded as a queued command
 * instead, and the slot cannot be handed to a new npc until
 * `ToriRSServer_WorldNpcReap` drains that queue — once per tick, after every
 * player's NPC_INFO for this tick has already gone out.
 */
void
ToriRSServer_WorldNpcFree(
    struct ToriRSServer* srv,
    int slot)
{
    struct ToriRSServerNpc* npc;

    assert(srv);
    if( slot < 0 || slot >= TORIRSSERVER_NPC_MAX )
        return;
    npc = &srv->npcs[slot];
    if( !npc->active )
        return; /* already dead (or already queued) — do not double-queue */

    /* The key's next npc is a new life (`npc_random_seed`), counted here
     * because `active` makes this once per npc. */
    (*npc_seed_lives_find(srv, npc_spawn_key(npc), 1))++;

    /*
     * A CORPSE THAT WAS NEVER SEEN TO DIE.
     *
     * The invariant behind every "it just disappeared", stated at the one
     * place every removal passes through. An npc that reached zero hitpoints
     * — the engine's death, a script's `npc_statsub`, anything — and is now
     * being taken off every client having never had its own `death_seq` put
     * on the wire is a death the player watched as a vanishing. Counting
     * animations ISSUED proves some played; only this counts the ones missed.
     *
     * Not an assert, and not conditional on HOW it died: an npc with no death
     * animation (`death_seq < 0`) and a room teardown removing living npcs
     * (`hitpoints > 0`) are both excluded rather than excused.
     */
    static int anim_lost = -1;
    if( anim_lost < 0 )
        anim_lost = getenv("TORIRSSERVER_ANIM_LOST") != NULL;
    if( anim_lost )
        fprintf(stderr,
                "torirsserver: npc_free type=%d slot=%d tick=%d hp=%d death_tick=%d "
                "stage=%d death_seq=%d sent=%d\n",
                npc->type, slot, srv->tick, npc->hitpoints, npc->death_tick,
                npc->death_stage, npc->death_seq, npc->death_seq_sent);
    /*
     * NOT WHILE ITS ANIMATION IS STILL QUEUED.
     *
     * See `ToriRSServerNpc.free_deferred_for_anim`. The encoders decide keep vs
     * remove from `active`, which the line below clears, so a removal issued
     * in the npc phase on the tick an animation was played takes the animation
     * off the wire with it. Held for one phase instead: NPC_INFO ships the
     * animation in phase 10, phase cleanup completes the free, and the client
     * sees the remove on the next tick. Once only — the flag stops the
     * deferred call from deferring again.
     */
    /*
     * AND NOT BEFORE THE CORPSE HAS OUTLIVED ITS OWN DEATH ANIMATION.
     *
     * `death_delay` is the engine's answer to "how long does a corpse lie
     * there" and it is tuned to the death sequence's length (2 ticks = 60
     * client cycles against `elemental_death`'s 59). The engine's own death
     * path honours it; a SCRIPT that plays the death itself and removes the
     * npc on its own clock does not, and its arithmetic was measured wrong —
     * a Nylocas Matomenos absorbed at the Maiden was removed on the very tick
     * its animation was played, so the client had one tick of a two-tick
     * animation, or none.
     *
     * Held here rather than corrected in each script: "a death animation is
     * seen in full" is a property of the engine, and the next encounter to
     * schedule its own death will not remember. The npc is already at zero
     * hitpoints and out of the fight; the only thing this extends is how long
     * the corpse is drawn.
     */
    /* `death_seq_tick < 0` means the stamp (phase cleanup) has not run yet,
     * which is to say the animation was played on THIS tick — the worst case
     * and the one that produced a removal in the same tick as the seq. */
    /*
     * NOT held between "death armed" and "death animation played", though it
     * is tempting. A removal landing in that window (a room teardown sweeping
     * the arena) does lose the animation — but holding it delays the teardown,
     * and the room lifecycle is load-bearing elsewhere: Sotetseg's maze form,
     * the room-empty deadline and instance-plane assertions all moved when it
     * was tried, six selftest failures' worth. A room being destroyed taking
     * its dying npcs with it is acceptable; the player is leaving it anyway.
     */

    if( npc->death_seq_sent &&
        (npc->death_seq_tick < 0 ||
         srv->tick <
             npc->death_seq_tick +
                 (npc->def ? npc->def : ToriRSServer_ContentNpcDefault())->death_delay) )
    {
        if( getenv("TORIRSSERVER_ANIM_LOST") )
            fprintf(stderr,
                    "torirsserver: npc_free HELD for the death animation: type=%d slot=%d "
                    "tick=%d (seq %d played at %d, needs %d tick(s))\n",
                    npc->type, slot, srv->tick, npc->death_seq, npc->death_seq_tick,
                    (npc->def ? npc->def : ToriRSServer_ContentNpcDefault())->death_delay);
        npc->free_wanted = 1;
        return;
    }

    if( (npc->masks & TORIRSSERVER_NMASK_ANIM) && !npc->free_deferred_for_anim )
    {
        npc->free_deferred_for_anim = 1;
        npc->free_wanted = 1;
        if( getenv("TORIRSSERVER_ANIM_LOST") )
            fprintf(stderr,
                    "torirsserver: npc_free HELD one phase: type=%d slot=%d tick=%d has "
                    "seq %d queued and would have been removed before it shipped\n",
                    npc->type, slot, srv->tick, npc->anim_id);
        return;
    }

    /* A `death_script` npc plays no engine death: its exit is its script's
     * (General Khazard's teleport, RSProx 4396 [471]..[476]). */
    if( npc->hitpoints == 0 && npc->death_seq >= 0 && !npc->death_seq_sent &&
        !npc->retired_out_of_view && !ToriRSServer_CombatNpcDeathScripted(npc) )
    {
        srv->silent_death_removals++;
        fprintf(stderr,
                "torirsserver: SILENT DEATH: npc type %d (slot %d) removed at 0 hp "
                "without its death animation (seq %d) ever being sent — the player "
                "saw it vanish\n",
                npc->type, slot, npc->death_seq);
    }

    /*
     * LIFT THE COLLISION STAMP, and do it here rather than at each caller.
     *
     * `active = 0` retires the npc from every list that walks the pool, but the
     * footprint it wrote into the scene with `npc_set_occupancy` is not part of
     * the pool — it is a bitmask on the collision map, and nothing else ever
     * clears it. So every npc that has ever died leaves a permanent, invisible
     * NPC_OCC block on the tiles it stopped on, for the rest of the run.
     *
     * Two selftest stanzas already knew ("do not measure this npc's ghost") and
     * cleared it by hand before setting `active = 0`; the real game had nobody
     * doing that. It is worst in an arena that kills things where the fight
     * happens: Verzik's room collapses six pillars during phase one and then
     * spawns exploding nylocas into the same floor, and the crabs walked into
     * ghosts they could not see and stalled — `npc_take_step` refused west,
     * north and south with the map reading perfectly clear, because
     * `map_blocked` answers on the map's own bits and occupancy is not one of
     * them.
     *
     * Idempotent: `collision_map_remove` is `&= ~mask`, so the handful of
     * callers that already cleared before calling in are unaffected.
     *
     * Below the deferred-free returns above on purpose — those come back to
     * this function later, and an npc still being drawn through its death
     * animation should still occupy its tile.
     */
    npc_set_occupancy(npc, 0);

    /* Below the held-free returns: the row is the tick the npc really left. */
    ToriRSServer_TicklogNpcFree(srv, slot);
    npc->active = 0;
    npc->pending_free = 1;

    if( srv->npc_free_queue_count < TORIRSSERVER_NPC_MAX )
    {
        struct ToriRSServerNpcFreeCmd* cmd = &srv->npc_free_queue[srv->npc_free_queue_count++];
        cmd->slot = slot;
        cmd->generation = npc->generation;
    }
    /* No overflow branch: the queue is sized to TORIRSSERVER_NPC_MAX and at most
     * one command per currently-active npc can ever be pending between
     * reaps, so `npc_free_queue_count` can never reach it. */
}

/*
 * Once per tick, from phase_cleanup, after every player's NPC_INFO for this
 * tick has already gone out (see ToriRSServer_WorldTick's phase order). This is
 * the only place a slot becomes eligible for `npc_spawn`'s scan again.
 */
void
ToriRSServer_WorldNpcReap(struct ToriRSServer* srv)
{
    assert(srv);
    for( int i = 0; i < srv->npc_free_queue_count; i++ )
    {
        struct ToriRSServerNpcFreeCmd* cmd = &srv->npc_free_queue[i];
        struct ToriRSServerNpc* npc = &srv->npcs[cmd->slot];

        /* Generation guard: defensive only (see the field's comment) — a
         * queued slot cannot legitimately be reused before this runs, since
         * `pending_free` is what blocks npc_spawn's scan from touching it. */
        if( npc->generation == cmd->generation )
            npc->pending_free = 0;
    }
    srv->npc_free_queue_count = 0;
}

/*
 * `npc_add`'s entry point. Same spawn, but content gets the slot back so the
 * script can act on the npc it just created — the reference leaves it active,
 * and without the slot there would be no way to say which of six identical
 * goblins was meant.
 */
int
ToriRSServer_WorldNpcSpawn(
    struct ToriRSServer* srv,
    int type,
    int x,
    int z,
    int level)
{
    return npc_spawn(srv, type, x, z, level);
}

struct ToriRSServerPlayer*
ToriRSServer_WorldNpcOwner(
    struct ToriRSServer* srv,
    const struct ToriRSServerNpc* npc)
{
    struct ToriRSServerPlayer* player;

    assert(srv);
    assert(npc);
    if( npc->owner_gen == 0 || npc->owner_pid < 0 || npc->owner_pid >= TORIRSSERVER_PLAYER_MAX )
        return NULL;
    player = &srv->players[npc->owner_pid];
    if( !player->active || player->login_generation != npc->owner_gen )
        return NULL;
    return player;
}

int
ToriRSServer_WorldNpcFindable(
    struct ToriRSServer* srv,
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player)
{
    assert(npc);
    /* null-sentinel: no player is a world-side search, which sees public npcs */
    if( !player )
        return npc->owner_gen == 0;
    return ToriRSServer_WorldNpcVisibleTo(srv, npc, player);
}

int
ToriRSServer_WorldNpcVisibleTo(
    struct ToriRSServer* srv,
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player)
{
    assert(npc);
    if( npc->owner_gen == 0 )
        return 1;
    assert(srv);
    assert(player);
    if( !player->active )
        return 0;
    return ToriRSServer_WorldNpcOwner(srv, npc) == player;
}

void
ToriRSServer_WorldNpcSetFollower(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerNpc* npc,
    int slot)
{
    assert(player);
    /* null-sentinel: NULL clears the follower */
    if( !npc || slot < 0 || slot >= TORIRSSERVER_NPC_MAX )
    {
        player->follower_slot = -1;
        player->follower_gen = 0;
        return;
    }
    player->follower_slot = slot;
    player->follower_gen = npc->generation;
}

struct ToriRSServerNpc*
ToriRSServer_WorldNpcFollower(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int* out_slot)
{
    struct ToriRSServerNpc* npc;

    if( out_slot )
        *out_slot = -1;
    assert(srv);
    assert(player);
    if( player->follower_slot < 0 ||
        player->follower_slot >= TORIRSSERVER_NPC_MAX ||
        player->follower_gen == 0 )
        return NULL;
    npc = &srv->npcs[player->follower_slot];
    /* The generation is the whole point: a dead follower whose slot has been
     * reused must resolve to nothing, not to its replacement. */
    if( !npc->active || npc->generation != player->follower_gen )
        return NULL;
    if( out_slot )
        *out_slot = player->follower_slot;
    return npc;
}

void
ToriRSServer_WorldNpcSetOwner(
    struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player)
{
    assert(npc);
    /* null-sentinel: NULL clears the owner */
    if( !player || !player->active )
    {
        npc->owner_pid = 0;
        npc->owner_gen = 0;
        return;
    }
    npc->owner_pid = player->pid;
    npc->owner_gen = player->login_generation;
}

/*
 * PathingEntity.takeStep against the current waypoint. Returns 1 when the npc
 * moved. Never uses ToriRSServer_SceneRoute — occupancy gates every attempt.
 */
/* Crew must reach work stations around deck furniture and other occupants.
 * Ordinary NPCs retain the reference's direct/naive movement. Use the existing
 * tile router on a private occupancy-aware snapshot so this does not change
 * player collision, scenery flags, or another NPC's movement policy. */
static int
npc_crew_route_step(struct ToriRSServerNpc* npc, int target_x, int target_z,
                   int extra, int coll_type, int* step_x, int* step_z)
{
    assert(npc);
    assert(step_x);
    assert(step_z);
    if( !npc->owner_gen || npc->size > 1 || coll_type != COLL_TYPE_NORMAL ) return 0;
    int category = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_CATEGORY, "sailing_crew");
    if( category < 0 || ToriRSServer_NpcCategory(npc->type) != category ) return 0;
    int instance = ToriRSServer_MapInstanceFind(npc->x, npc->z);
    if( !instance || ToriRSServer_MapInstanceFind(target_x, target_z) != instance ) return 0;
    struct ToriRSServerSceneWindow* window = ToriRSServer_SceneWindowFind(npc->x, npc->z);
    if( !window || !ToriRSServer_SceneWindowContains(window, target_x, target_z) ) return 0;
    struct ToriRSServerSceneWindow* previous = ToriRSServer_SceneBoundWindow();
    ToriRSServer_SceneBindWindow(window);
    struct CollisionMap* source = ToriRSServer_SceneCollision(npc->level);
    int base_x = ToriRSServer_SceneBaseX();
    int base_z = ToriRSServer_SceneBaseZ();
    struct CollisionMap* route = NULL;
    if( source )
    {
        route = collision_map_new(ToriMem_ServerWorld(), source->size_x, source->size_z);
        assert(route);
        route->route_window = source->route_window;
        for( int i = 0; i < source->size_x * source->size_z; ++i )
        {
            int flags = source->flags[i];
            route->flags[i] = flags | ((flags & extra) ? COLL_FLAG_LOC : 0);
        }
    }
    ToriRSServer_SceneBindWindow(previous);
    if( !route ) return 0;
    struct CollisionNearestOpts nearest;
    ToriRSServer_SceneOpNearestOpts(&nearest);
    int path_x[1], path_z[1];
    int count = collision_map_route_tiles(
        route, npc->x - base_x, npc->z - base_z, target_x - base_x, target_z - base_z,
        NULL, &nearest, path_x, path_z, 1, NULL, NULL, NULL);
    collision_map_free(route);
    if( count <= 0 ) return 0;
    int dx = path_x[0] + base_x - npc->x;
    int dz = path_z[0] + base_z - npc->z;
    if( !ToriRSServer_SceneCanTravelTyped(
            npc->level, npc->x, npc->z, dx, dz, 1, extra, coll_type) ) return 0;
    *step_x = dx;
    *step_z = dz;
    return 1;
}

static int
npc_take_step(struct ToriRSServerNpc* npc)
{
    int wp_x;
    int wp_z;
    int dx;
    int dz;
    int try_dx;
    int try_dz;
    int prev_x;
    int prev_z;
    int extra;
    int size;
    int coll_type;
    int moved = 0;

    assert(npc);
    if( npc->waypoint_index < 0 )
        return 0;
    /*
     * Frozen: the route is kept, the step is not taken. Keeping the waypoints
     * is deliberate — an npc that was walking somewhere when the freeze landed
     * resumes to the same place when it melts, which is what the live game
     * does and what dropping the route would silently change.
     */
    if( npc->frozen_ticks > 0 )
        return 0;

    wp_x = npc->waypoints[npc->waypoint_index].x;
    wp_z = npc->waypoints[npc->waypoint_index].z;
    if( wp_x == npc->x && wp_z == npc->z )
    {
        npc->waypoint_index--;
        if( npc->waypoint_index < 0 )
            return 0;
        wp_x = npc->waypoints[npc->waypoint_index].x;
        wp_z = npc->waypoints[npc->waypoint_index].z;
    }

    dx = wp_x > npc->x ? 1 : (wp_x < npc->x ? -1 : 0);
    dz = wp_z > npc->z ? 1 : (wp_z < npc->z ? -1 : 0);
    if( dx == 0 && dz == 0 )
        return 0;

    prev_x = npc->x;
    prev_z = npc->z;
    extra = npc_travel_extra(npc);
    size = npc->size > 0 ? npc->size : 1;
    /* The npc's own move restriction, not everyone's: a swimmer walks where the
     * map blocks, an indoors npc will not leave the roof. */
    coll_type = npc_collision_type(npc);
    if( npc->owner_gen && ToriRSServer_FamiliarDebug() )
        fprintf(stderr,
            "crew_path type=%d level=%d size=%d collision=%d category=%d expected=%d extra=%x "
            "from=%d,%d to=%d,%d source=%x next=%x\n",
            npc->type, npc->level, size, coll_type, ToriRSServer_NpcCategory(npc->type),
            ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_CATEGORY, "sailing_crew"), extra,
            npc->x, npc->z, wp_x, wp_z,
            ToriRSServer_SceneTileFlags(npc->level,npc->x,npc->z),
            ToriRSServer_SceneTileFlags(npc->level,npc->x+dx,npc->z+dz));
    try_dx = 0;
    try_dz = 0;

    /*
     * Diagonal first, at every size.
     *
     * This used to be gated on `size == 1`, which is not what the reference
     * does: `PathingEntity.takeStep` tries the diagonal, then the X leg, then
     * the Z leg, and leaves the footprint entirely to `canTravel`. Ours already
     * had the footprint half — `collision_map_can_travel_typed` carries the
     * size-2 three-tile diagonal check and a size>=3 corners-plus-mid-edge loop,
     * both written against StepValidator — so the gate was refusing a step the
     * collision map was ready to answer.
     *
     * What it cost: every npc bigger than 1x1 walked in an L. A Nylocas
     * Matomenos is size 2, and a crab that should cut the corner of the Maiden's
     * arena on the diagonal instead walked six tiles west and then six tiles
     * south — the same total distance, a visibly wrong path, and one that runs
     * along the rows the other crabs are queued on instead of away from them.
     * "The nylocas do not path correctly towards Maiden" is this line.
     */
    if( npc_crew_route_step(npc, wp_x, wp_z, extra, coll_type, &try_dx, &try_dz) )
    {
        /* The first tile of the route is already checked with NPC blockers. */
    }
    else if( dx != 0 && dz != 0 &&
        ToriRSServer_SceneCanTravelTyped(npc->level, npc->x, npc->z, dx, dz, size, extra,
                                       coll_type) )
    {
        try_dx = dx;
        try_dz = dz;
    }
    else if( dx != 0 && ToriRSServer_SceneCanTravelTyped(npc->level, npc->x, npc->z, dx, 0, size,
                                                       extra, coll_type) )
    {
        try_dx = dx;
        try_dz = 0;
    }
    else if( dz != 0 && ToriRSServer_SceneCanTravelTyped(npc->level, npc->x, npc->z, 0, dz, size,
                                                       extra, coll_type) )
    {
        try_dx = 0;
        try_dz = dz;
    }
    /* else stall — keep waypoint */

    /* A zone the script debugger halted is a wall to everything outside it:
     * the npc keeps its route and waits at the edge. */
    if( (try_dx != 0 || try_dz != 0) &&
        ToriRSServer_DebugHaltRefusesStep(npc->x, npc->z, npc->x + try_dx, npc->z + try_dz,
                                          npc->level) )
    {
        try_dx = 0;
        try_dz = 0;
    }

    npc->last_step_x = prev_x;
    npc->last_step_z = prev_z;

    if( try_dx != 0 || try_dz != 0 )
    {
        int dir = ToriRSServer_StepDirection(try_dx, try_dz);

        npc_set_occupancy(npc, 0);
        npc->x += try_dx;
        npc->z += try_dz;
        npc_set_occupancy(npc, 1);
        /*
         * First step of the tick fills `step_dir`, a second fills `run_dir`.
         *
         * `step_dir` is cleared in phase 11, after every observer's NPC_INFO
         * has been written, so "already set" means "already stepped this tick"
         * and needs no separate counter — the same thing `walkDir !== -1`
         * means in `PathingEntity.processMovement`.
         */
        if( npc->step_dir < 0 )
            npc->step_dir = dir;
        else
            npc->run_dir = dir;
        /* A step is also a turn, and the facing outlives the step. */
        if( dir >= 0 )
            npc->face_dir = dir;
        moved = 1;
        if( npc->x == wp_x && npc->z == wp_z )
            npc->waypoint_index--;
    }
    return moved;
}

/*
 * One step of an npc's walk toward a tile via the naive pathfinder.
 *
 * NPCs never flood — collision_map_naive_path (through the scene helper) queues
 * a single waypoint, then takeStep advances one tile. When footprints already
 * overlap, naive_path itself picks a random cardinal (randomWalk).
 *
 * Returns 1 when the npc moved this tick.
 */
int
ToriRSServer_WorldNpcWalkTo(
    struct ToriRSServerNpc* npc,
    int target_x,
    int target_z)
{
    const struct ToriRSServerNpcDef* def;
    int out_x;
    int out_z;
    int size;
    unsigned* rng = NULL;
    unsigned local_rng;

    assert(npc);
    def = npc->def ? npc->def : ToriRSServer_ContentNpcDefault();
    if( def->nomove || def->moverestrict == 5 )
        return 0;

    size = npc->size > 0 ? npc->size : 1;
    /*
     * Standing on the destination is only "nowhere to go" for a 1x1 npc.
     *
     * `npc->x/npc->z` is the south-west anchor, so for anything bigger this
     * compares one corner of the footprint against the target and answers for
     * the whole square. A player walks through npcs (`player_travel_extra`
     * reads no NPC_OCC), so ending up on a cow's anchor tile is ordinary — and
     * this then refused to move the cow off, forever. The cow overlapped the
     * player, an overlap is not attack range, and the fight it had been dragged
     * into could not start: it stood on the player's head until one of them
     * walked away.
     *
     * `collision_map_naive_path` already has the answer for the general case —
     * intersecting footprints pick a random cardinal, `randomWalk` in the
     * reference — so all this has to do is stop short-circuiting past it.
     */
    if( size == 1 && npc->x == target_x && npc->z == target_z )
        return 0;

    /* Prefer the world's RNG when we can reach it through a live player. */
    if( npc->def )
    {
        /* walk_to has no srv; seed from tick-ish last_step as a stable stand-in
         * when the caller did not pass a server. Occupancy randomWalk still
         * advances whatever we give it. */
    }
    local_rng = (unsigned)(npc->x * 73856093u ^ (unsigned)npc->z * 19349663u ^
                           (unsigned)npc->stuck_counter);
    rng = &local_rng;

    if( !ToriRSServer_SceneNaivePath(
            npc->level, npc->x, npc->z, target_x, target_z, size, size, 1, 1,
            npc_travel_extra(npc), rng, &out_x, &out_z) )
    {
        npc_clear_waypoints(npc);
        return 0;
    }

    /*
     * LostCity's findNaivePath can return the source tile when already aligned
     * cardinally with a 1x1 dest (the perimeter walk lands on src, then the
     * `currX !== destX && currZ !== destZ` loop never runs). They discard that
     * result rather than queueing it; queuing it here would make take_step clear
     * the waypoint and look permanently stuck. Patrol does not use this path —
     * it queues the absolute waypoint and takeSteps (Npc.patrolMode).
     */
    if( out_x == npc->x && out_z == npc->z )
    {
        npc->stuck_counter++;
        return 0;
    }

    npc_queue_waypoint(npc, out_x, out_z);
    if( npc_take_step(npc) )
    {
        npc->stuck_counter = 0;
        return 1;
    }
    npc->stuck_counter++;
    return 0;
}

/*
 * One step away from a tile — `playerescape`. Queues a DIAGONAL away waypoint
 * and takeSteps; stuck_counter is the caller's.
 *
 * The quadrant comes from `>=` comparisons, never from a sign, and that is the
 * whole of the port's correctness here. `Npc.playerEscapeMode`
 * (LostCity engine/src/engine/entity/Npc.ts:788) picks one of SOUTH_WEST /
 * NORTH_WEST / SOUTH_EAST / NORTH_EAST by asking `target.x >= this.x` and
 * `target.z >= this.z`, so a target on the same row or column still yields a
 * diagonal — there is no cardinal escape direction in the reference at all.
 *
 * This used to take `-sign_of(delta)` per axis, which is zero when the two
 * share a row. That made the waypoint a pure cardinal, and a cardinal has
 * exactly one candidate: `npc_take_step` tries the diagonal, then the X leg,
 * then the Z leg, so a zeroed axis deletes the third option. Hans stands due
 * west of the player on the same z, his one westward candidate is blocked, and
 * he stalls forever — with a southward step available and never considered.
 */
static int
npc_step_away(
    struct ToriRSServerNpc* npc,
    int target_x,
    int target_z)
{
    int dx;
    int dz;

    assert(npc);
    dx = target_x >= npc->x ? -1 : 1;
    dz = target_z >= npc->z ? -1 : 1;
    npc_queue_waypoint(npc, npc->x + dx, npc->z + dz);
    return npc_take_step(npc);
}

/** Chebyshev tiles between an npc and the player. */
int
npc_player_range(
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player)
{
    int dx = npc->x - player->x;
    int dz = npc->z - player->z;

    if( dx < 0 )
        dx = -dx;
    if( dz < 0 )
        dz = -dz;
    return dx > dz ? dx : dz;
}

/*
 * Edge-to-edge Chebyshev, the reference's `CoordGrid.distanceTo` — the gap
 * between the two FOOTPRINTS, not between their south-west corners.
 *
 * `npc_player_range` above measures corners, which for the size-1 npcs that
 * dominate the roster is the same number. It is not the same number for
 * anything bigger: a 3x3 npc standing shoulder to shoulder with the player is
 * one tile away by this measure and three by the other. Modes that ask "is the
 * player *beside* me" have to use this one or every large npc answers no while
 * touching them.
 */
static int
npc_player_distance(
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player)
{
    int size = npc->size > 0 ? npc->size : 1;
    int dx = 0;
    int dz = 0;

    if( npc->x > player->x )
        dx = npc->x - player->x;
    else if( player->x > npc->x + size - 1 )
        dx = player->x - (npc->x + size - 1);
    if( npc->z > player->z )
        dz = npc->z - player->z;
    else if( player->z > npc->z + size - 1 )
        dz = player->z - (npc->z + size - 1);
    return dx > dz ? dx : dz;
}

/*
 * Is the player in this npc's MELEE reach -- the footprints flush on a
 * cardinal side (never a corner, never overlapping) and no wall on the shared
 * edge? The reference's reachExclusiveRectangle, which is what LostCity asks
 * before an npc's op on a player fires (see the opplayer arrival below);
 * torirs_server_combat.c in_attack_range_with asks the same of a melee swing.
 */
static int
npc_player_melee_reached(
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player)
{
    int size = npc->size > 0 ? npc->size : 1;
    int dx = 0;
    int dz = 0;

    assert(npc);
    assert(player);
    if( npc->x > player->x )
        dx = npc->x - player->x;
    else if( player->x > npc->x + size - 1 )
        dx = player->x - (npc->x + size - 1);
    if( npc->z > player->z )
        dz = npc->z - player->z;
    else if( player->z > npc->z + size - 1 )
        dz = player->z - (npc->z + size - 1);
    if( dx + dz != 1 )
        return 0;
    return ToriRSServer_SceneMeleeReached(npc->level, player->x, player->z, npc->x, npc->z, size);
}

/*
 * One step toward the player, for every player-facing npc mode including
 * `playerfollow`. Naive destination handles the perimeter, so the npc ends up
 * beside the player rather than on them.
 *
 * The tile is the player's CURRENT one, not their published `follow_x/follow_z`.
 * That is the reference: `Npc.playerFollowMode` -> `Npc.pathToTarget` ->
 * `PathingEntity.naivePathToTarget`, which calls `findNaivePath` with
 * `this.target.x, this.target.z`. `followX/followZ` is read in exactly one
 * place in the whole reference engine — `Player.pathToPathingTarget`, for a
 * player using the "Follow" op on another player (OPPLAYER3/APPLAYER3) — and
 * nowhere in the npc mode machine. The follow *dance*
 * (docs/OSRS_PATHING_LOS.md section 5) is a player-on-player mechanic; an npc
 * follower simply walks at whoever it is following.
 *
 * This used to path to `player->follow_x/follow_z`, and that was stale twice
 * over. `follow_x` is published at the top of `advance_player`, so it is
 * already the tile before the player's *last* step; the npc phase runs before
 * the player phase, so by the time an npc reads it the player has taken
 * another step on top of that. A familiar aimed two tiles behind its owner
 * never caught up while the owner was moving — it held a four-tile gap over an
 * eight-tile walk and only closed once they stopped.
 */
static int
npc_walk_to_player(
    struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player)
{
    assert(npc);
    assert(player);
    return ToriRSServer_WorldNpcWalkTo(npc, player->x, player->z);
}

int
ToriRSServer_WorldNpcWalkToApproach(
    struct ToriRSServerNpc* npc,
    int target_x,
    int target_z,
    struct CollisionApproach const* approach)
{
    const struct ToriRSServerNpcDef* def;

    assert(npc);
    assert(approach);
    def = npc->def ? npc->def : ToriRSServer_ContentNpcDefault();
    if( ToriRSServer_SceneReached(npc->level, npc->x, npc->z, target_x, target_z, approach) )
        return 0;
    if( def->nomove || def->moverestrict == 5 )
        return 0;

    /* Naive destination already walks the perimeter of a larger footprint when
     * dest width/height are passed; approach rects are 1x1 here for NPCs. */
    return ToriRSServer_WorldNpcWalkTo(npc, target_x, target_z);
}

int
ToriRSServer_WorldNpcRouteApproach(
    struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc,
    int target_x,
    int target_z)
{
    const struct ToriRSServerNpcDef* def;
    int path_x[TORIRSSERVER_STEP_MAX];
    int path_z[TORIRSSERVER_STEP_MAX];
    int turn_x[TORIRSSERVER_WAYPOINT_MAX];
    int turn_z[TORIRSSERVER_WAYPOINT_MAX];
    int turns = 0;
    int steps;
    struct CollisionApproach approach;

    assert(srv);
    assert(npc);
    /* A script steering the npc holds its wander roll off for the next npc
     * phase: asked every tick, the roll never fires, so an npc that arrived
     * and is asked again stands where the route left it instead of being sent
     * to a random tile round its spawn. Stop asking and the roam resumes. */
    if( npc->next_roam_tick < srv->tick + 2 )
        npc->next_roam_tick = srv->tick + 2;
    memset(&approach, 0, sizeof(approach));
    approach.kind = COLL_APPROACH_RECT_ADJACENT;
    approach.loc_width = 1;
    approach.loc_length = 1;
    approach.mover_size = npc->size > 0 ? npc->size : 1;
    def = npc->def ? npc->def : ToriRSServer_ContentNpcDefault();
    if( def->nomove || def->moverestrict == 5 )
        return 0;
    /*
     * Routed against what the npc's own steps test (npc_take_step:
     * npc_travel_extra + npc_collision_type), so the route is one its steps
     * can walk: other npcs' occupancy included -- an npc whose blockwalk is
     * none stamps none, and this npc's own blockwalk=none ignores npcs, both
     * exactly as the step does -- and its OWN footprint lifted for the flood,
     * or the 5x5 square it stands on walls in every route that crosses back
     * over it. Without the occupancy a 5x5 was routed straight through the
     * baboons beside Ba-Ba's throne and stood at the first one for good
     * (stuck_counter climbing, ToA 2026-10-19).
     */
    npc_set_occupancy(npc, 0);
    steps = ToriRSServer_SceneRouteSized(npc->level, npc->x, npc->z, target_x, target_z,
                                         &approach, npc_travel_extra(npc), npc_collision_type(npc),
                                         path_x, path_z, TORIRSSERVER_STEP_MAX, NULL, NULL);
    /*
     * Occupancy can close every way out -- an npc parked against the only
     * side a big npc can leave by. The map's own route is then the one to
     * hold: the step test refuses it at the occupant, and the npc goes the
     * moment the occupant does, rather than not being told where to go.
     */
    if( steps < 0 )
        steps = ToriRSServer_SceneRouteSized(npc->level, npc->x, npc->z, target_x, target_z,
                                             &approach, 0, npc_collision_type(npc), path_x,
                                             path_z, TORIRSSERVER_STEP_MAX, NULL, NULL);
    npc_set_occupancy(npc, 1);
    if( steps <= 0 )
    {
        /* Arrived (0) or unreachable (-1): either way nothing to walk. */
        npc_clear_waypoints(npc);
        return 0;
    }
    /* The route's corners, as queue_path_as_waypoints keeps a player's: a run
     * of one direction is one waypoint, which npc_take_step's diagonal-then-X-
     * then-Z step walks tile for tile. A route longer than the queue keeps
     * its source end, and the script asks again. */
    for( int i = 0; i < steps; i++ )
    {
        int const from_x = i == 0 ? npc->x : path_x[i - 1];
        int const from_z = i == 0 ? npc->z : path_z[i - 1];
        int const dx = path_x[i] - from_x;
        int const dz = path_z[i] - from_z;

        if( i < steps - 1 && path_x[i + 1] - path_x[i] == dx && path_z[i + 1] - path_z[i] == dz )
            continue;
        if( turns >= TORIRSSERVER_WAYPOINT_MAX )
            break;
        turn_x[turns] = path_x[i];
        turn_z[turns] = path_z[i];
        turns++;
    }
    for( int i = 0; i < turns; i++ )
    {
        npc->waypoints[i].x = (int16_t)turn_x[turns - 1 - i];
        npc->waypoints[i].z = (int16_t)turn_z[turns - 1 - i];
    }
    npc->waypoint_index = turns - 1;
    npc->waypoint_scripted = 1;
    npc->waypoint_routed = 1;
    return 1;
}

/*
 * The player a standing mode is being held against, or NULL.
 *
 * Three answers in priority order, and the order is the point:
 *
 *  1. An owned npc's owner. A familiar's modes are about its owner and nobody
 *     else, and a stale owner fails closed rather than transferring.
 *  2. The player `npc_setmode` named — the reference's `PathingEntity.target`.
 *  3. `srv->active_player`, for a mode that arrived without a target: combat
 *     sets `applayer2` directly, and the world spawner sets `playerface` on a
 *     familiar before there is a script to name anybody.
 *
 * (3) was until now the *only* answer, which is how "the npc I am talking to
 * wanders off" survived: phase 4 belongs to no player, so `active_player` is
 * whoever happened to be served last, and every range test in the mode machine
 * was measured against them.
 */
static struct ToriRSServerPlayer*
npc_mode_player(
    struct ToriRSServer* srv,
    const struct ToriRSServerNpc* npc)
{
    if( npc->owner_gen != 0 )
        return ToriRSServer_WorldNpcOwner(srv, npc);
    if( npc->mode_target_gen != 0 )
    {
        struct ToriRSServerPlayer* player;

        if( npc->mode_target_pid < 0 || npc->mode_target_pid >= TORIRSSERVER_PLAYER_MAX )
            return NULL;
        player = &srv->players[npc->mode_target_pid];
        if( !ToriRSServer_PlayerIsValid(player) || player->login_generation != npc->mode_target_gen )
            return NULL;
        return player;
    }
    return srv->active_player;
}

/*
 * `Npc.validateTarget()` — is the player this standing mode is about still a
 * player this standing mode can be about?
 *
 * The reference runs it before every targeted mode and calls `resetDefaults()`
 * when it fails, which is the whole of "except under certain conditions": a
 * held npc goes back to wandering when the player changes floor, when they
 * walk past the record's `maxrange` leash from where the npc spawned, or when
 * they stop existing. Nothing else releases it — a conversation does not end
 * the mode, walking away does.
 *
 * Every player-targeted mode, the `opplayer<n>`/`applayer<n>` errands
 * included, as the reference does. They used to be exempt on the theory that
 * the combat leash (`torirs_server_combat.c:target_within_maxrange`) already
 * held them. It does not: that leash ends the FIGHT
 * (`ToriRSServer_CombatStopNpc` clears `combat_target`) and leaves the mode a
 * script set. Every dark wizard cast ends in `npc_setmode(applayer2)`, so once
 * the combat leash let go the errand walked the wizard after the player with no
 * leash, cast on arrival, re-armed itself, and followed him across the map
 * (live session 2026-11-17 02:48 UTC).
 */
int
npc_mode_target_valid(
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player)
{
    const struct ToriRSServerNpcDef* def;
    int maxrange;
    int dx;
    int dz;
    int from_spawn;

    assert(npc);
    assert(player);
    if( npc->mode < TORIRSSERVER_NPCMODE_PLAYERESCAPE || npc->mode > TORIRSSERVER_NPCMODE_APPLAYER5 )
        return 1;
    if( npc->level != player->level )
        return 0;
    /* `targetWithinMaxRange` returns true for `playerfollow` before it looks at
     * anything: a familiar has to be able to follow its owner off the map
     * square it was summoned on. */
    if( npc->mode == TORIRSSERVER_NPCMODE_PLAYERFOLLOW )
        return 1;

    def = npc->def ? npc->def : ToriRSServer_ContentNpcDefault();
    maxrange = def->maxrange;
    dx = player->x - npc->spawn_x;
    dz = player->z - npc->spawn_z;
    if( dx < 0 )
        dx = -dx;
    if( dz < 0 )
        dz = -dz;
    from_spawn = dx > dz ? dx : dz;

    if( npc->mode >= TORIRSSERVER_NPCMODE_OPPLAYER1 )
    {
        /* An owned npc's home is its owner, not its summon tile: the combat
         * leash measures a familiar from the owner (`tile_within_maxrange`),
         * and this spawn-anchored test would stop it fighting anywhere its
         * owner had walked. Its fight is held by that leash instead. */
        if( npc->owner_gen != 0 )
            return 1;
        /* `checkApTrigger`: the target's SW tile within `maxrange +
         * attackrange` of the spawn -- an AP npc fires from range, so it may
         * hold a target that far beyond the tiles it will walk to. */
        if( npc->mode >= TORIRSSERVER_NPCMODE_APPLAYER1 )
            return from_spawn <= maxrange + (def->attackrange > 0 ? def->attackrange : 0);
        /* `checkOpTrigger`: `maxrange + 1`, less the corner tile -- the same
         * square as the combat leash. */
        if( from_spawn > maxrange + 1 )
            return 0;
        return !(dx == maxrange + 1 && dz == maxrange + 1);
    }

    /* Escape has its own clause in the reference and it is not the general one:
     * an npc fleeing is *supposed* to end up far from its spawn, so the mode
     * survives until BOTH it and the player it is fleeing are past the leash.
     * Using the general test here would cancel the flight the moment it worked. */
    if( npc->mode == TORIRSSERVER_NPCMODE_PLAYERESCAPE )
    {
        int npc_dx = npc->x - npc->spawn_x;
        int npc_dz = npc->z - npc->spawn_z;
        int npc_from_spawn;

        if( npc_dx < 0 )
            npc_dx = -npc_dx;
        if( npc_dz < 0 )
            npc_dz = -npc_dz;
        npc_from_spawn = npc_dx > npc_dz ? npc_dx : npc_dz;
        return !(from_spawn > maxrange && npc_from_spawn > maxrange);
    }
    return from_spawn <= maxrange + 1;
}

/*
 * `npc_setmode`, once per tick per npc.
 *
 * 253 of the LostCity tree's `npc_setmode` calls name eleven modes and 162 of
 * them are `none`/`null` — "stop what you were doing" — so the machine is much
 * smaller than the numbering suggests. What it covers, and what it does not,
 * is stated rather than silently approximated: an unhandled mode warns once and
 * falls back to `none`, because an npc quietly standing still is the failure
 * that reads as "the script did not run".
 *
 * Returns 1 when the mode took the npc's movement for this tick, so the roam
 * below leaves it alone.
 */
/*
 * 1 when the active player's latched interaction points into a zone the
 * script debugger halted. The interaction is held, not cleared: the player
 * stands, and the op fires once the zone resumes.
 */
static int
interaction_target_debug_hidden(struct ToriRSServer* srv)
{
    const struct ToriRSServerPlayer* player = srv->active_player;
    const struct ToriRSServerInteraction* interaction = &player->interaction;

    if( !srv->debug_halt || !srv->debug_halt->any )
        return 0;
    if( interaction->kind == TORIRSSERVER_INTERACT_NPC )
    {
        const struct ToriRSServerNpc* npc;

        if( interaction->npc_slot < 0 || interaction->npc_slot >= TORIRSSERVER_NPC_MAX )
            return 0;
        npc = &srv->npcs[interaction->npc_slot];
        return TORIRSSERVER_DEBUG_HIDDEN(srv, npc->x, npc->z, npc->level);
    }
    if( interaction->kind == TORIRSSERVER_INTERACT_PLAYER )
    {
        const struct ToriRSServerPlayer* other;

        if( interaction->npc_slot < 0 || interaction->npc_slot >= TORIRSSERVER_PLAYER_MAX )
            return 0;
        other = &srv->players[interaction->npc_slot];
        return TORIRSSERVER_DEBUG_HIDDEN(srv, other->x, other->z, other->level);
    }
    if( interaction->kind == TORIRSSERVER_INTERACT_NONE )
        return 0;
    return TORIRSSERVER_DEBUG_HIDDEN(srv, interaction->x, interaction->z, interaction->level);
}

int
npc_run_mode(
    struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc,
    int slot)
{
    struct ToriRSServerPlayer* player;
    int range;

    /* The three targetless modes first, in the reference's own order, and
     * before any player is resolved — `processMovementInteraction` dispatches
     * none/wander/patrol without ever looking at a target. Requiring a player
     * up here is why patrol used to stop dead in a world nobody is logged into,
     * and why an npc holding a stale standing mode fell through to the roam
     * instead of being reset by the gate below. */
    if( npc->mode == TORIRSSERVER_NPCMODE_NONE || npc->mode == TORIRSSERVER_NPCMODE_NULL )
        return 0;
    if( npc->mode == TORIRSSERVER_NPCMODE_WANDER )
        return 0; /* The roam below is what wander means. */

    if( npc->mode == TORIRSSERVER_NPCMODE_PATROL )
    {
        player = NULL;
        range = 0;
    }
    else
    {
        player = npc_mode_player(srv, npc);
        /* No target, or one that no longer qualifies: back to the default mode,
         * and no movement this tick — `resetDefaults(); return;` is where the
         * reference's targeted dispatch ends. */
        if( !player || !npc_mode_target_valid(npc, player) )
        {
            ToriRSServer_NpcResetDefaults(npc);
            return 0;
        }
        /* A target in a zone the script debugger halted is out of reach:
         * the npc stands where it is and does not act, and keeps its mode so
         * the fight carries on when the zone is resumed. */
        if( TORIRSSERVER_DEBUG_HIDDEN(srv, player->x, player->z, player->level) )
            return 1;
        range = npc_player_range(npc, player);
    }

    /* Every player-facing mode faces the player; only some of them move.
     *
     * By pid — `player` is right here and used for the range and the steps, so
     * naming it in the face id too costs nothing and makes the id mean the same
     * person on every observer's stream.
     *
     * Which player it is is now `npc_mode_player` — the owner, else the player
     * `npc_setmode` named, else the phase's leftover `active_player`. Only the
     * last of those three is a guess, and it is only reached by a mode nobody
     * named a target for. */
    if( player && npc->mode >= TORIRSSERVER_NPCMODE_PLAYERESCAPE )
        ToriRSServer_NpcFacePlayer(npc, player->pid);

    /*
     * `npc->follow_x/follow_z` is this npc's OWN published previous tile — the
     * reference's `PathingEntity.followX`, what anything following *it* would
     * aim at. The npc phase publishes it once per turn off `npc->last_step_*`,
     * and so do spawn and respawn.
     *
     * A block here used to overwrite it with the *player's* previous tile on
     * every turn an npc spent in a player-facing mode, which is a different
     * entity's snapshot in this npc's field. Nothing reads it yet, so it was
     * silent — but it is exactly the value a follower-of-a-follower would path
     * to, and it disagreed with the three other sites that set it.
     */

    switch( npc->mode )
    {
    case TORIRSSERVER_NPCMODE_PLAYERESCAPE:
        if( range < 8 )
        {
            if( !npc_step_away(npc, player->x, player->z) )
                npc->stuck_counter++;
            else
                npc->stuck_counter = 0;
        }
        if( npc->stuck_counter >= 5 )
        {
            ToriRSServer_NpcResetDefaults(npc);
            npc->stuck_counter = 0;
        }
        return 1;

    case TORIRSSERVER_NPCMODE_PLAYERFOLLOW:
        /*
         * Up to TWO tiles a tick, which is what makes this mode different from
         * every other mover here.
         *
         * A follower that walks cannot follow an owner who runs: the owner
         * covers two tiles a tick and the follower one, so the gap grows by a
         * tile every tick for as long as they keep going. Measured over an
         * eight-tile run the familiar was five tiles back and still losing
         * ground, and nothing in `playerfollow` leashes it, so a run across
         * Lumbridge left it wherever it ran out of ticks. That is the shape of
         * "my familiar does not follow me".
         *
         * Re-pathing rather than draining a queued route is what naive
         * following is — there is no route, `ToriRSServer_WorldNpcWalkTo` picks
         * the next tile fresh each time — so the second tile is a second call,
         * and `npc_take_step` files its direction in `run_dir` for NPC_INFO's
         * two-step op.
         *
         * The second step is gated on still being more than a tile away, so a
         * follower already at the owner's shoulder walks. That is the observed
         * behaviour: a familiar keeping station strolls, and one that got left
         * behind sprints until it catches up.
         *
         * Combat pursuit (`torirs_server_combat.c`) deliberately does NOT do this.
         * Outrunning a monster is a mechanic; outrunning your own familiar is
         * not.
         */
        if( range > 1 )
        {
            npc_walk_to_player(npc, player);
            if( npc_player_range(npc, player) > 1 )
                npc_walk_to_player(npc, player);
        }
        return 1;

    case TORIRSSERVER_NPCMODE_PLAYERFACECLOSE:
        /*
         * Face, and HOLD STILL. This is the mode `~chatnpc` puts a speaking npc
         * into, and holding still is its entire job: a wanderer you start a
         * conversation with must not stroll off to the next tile of its radius
         * while the player is reading, and the npc you asked to bank must not
         * drift out of the bank booth mid-transaction.
         *
         * `Npc.playerFaceCloseMode` calls no mover at all. This walked toward
         * the player instead, which is a *different* mode — `playerfollow` —
         * and had the npc shouldering onto the player's tile whenever the
         * conversation started at range.
         *
         * More than a tile away and the mode is over: `resetDefaults()`, back
         * to wandering or patrolling. That is how you leave — walking away from
         * an npc releases it, and nothing else does. The distance is
         * footprint-to-footprint, so a 3x3 npc counts as beside the player when
         * it is touching them rather than three tiles out and instantly free.
         */
        if( npc_player_distance(npc, player) > 1 )
            ToriRSServer_NpcResetDefaults(npc);
        return 1;

    case TORIRSSERVER_NPCMODE_PLAYERFACE:
        /*
         * Face only, and no distance clause — the difference from
         * `playerfaceclose`, and the reason `~chatnpcrange` uses it: a
         * conversation held across a fence or a counter would end on its first
         * line under the one-tile rule.
         *
         * What ends it is `npc_mode_target_valid` above — the record's
         * `maxrange` leash measured from the npc's spawn tile, a floor change,
         * or the player going away.
         *
         * FACING IS NOT HOLDING STILL. The mode calls no mover of its own, but
         * a walk a SCRIPT queued (`npc_walk`) is walked, by the noMode drain
         * below, with the latch above still on the player. That is the OSRS
         * rule for an npc with an interaction target: the client turns it to
         * the faced entity every cycle and the step does not override it, so
         * a boss stepping out from under her tank, or closing on him, keeps
         * looking at him (owner 2026-10-13: "Verzik needs to maintain her face
         * entity towards the tank even if she is pathing 'away'"; Blert reads
         * her tank as her interacting target through P3,
         * VerzikDataTracker.java:651).
         *
         * Before, the only way to walk was `npc_setmode(none)` first, which
         * drops the target, so `ToriRSServer_NpcFaceClearIfIdle` sent "face
         * nobody" at the end of the turn and every observer saw her turn to
         * the direction of travel on each step. LostCity's `playerFaceMode`
         * has no `updateMovement()`; its bosses walk while facing through
         * `aiMode`'s chase, which content here does not use (Verzik is
         * `retaliate=no` so her scripted walk owns her movement).
         *
         * Scripted only: a waypoint wander rolled, or a chase left behind, is
         * not walked under this mode, so `~chatnpcrange` still holds a
         * wanderer where the conversation found it.
         */
        if( npc->waypoint_index >= 0 && npc->waypoint_scripted )
            return 0;
        return 1;

    default:
        break;
    }

    /*
     * `opplayer<n>` walks the npc to the player and runs `[ai_opplayer<n>]` on
     * arrival; `applayer<n>` runs `[ai_applayer<n>]` as soon as it is in range
     * without closing. Both then drop back to `none` — the mode describes an
     * errand, not a standing state, and an npc left in it would re-fire its
     * trigger every tick.
     */
    if( npc->mode >= TORIRSSERVER_NPCMODE_OPPLAYER1 && npc->mode <= TORIRSSERVER_NPCMODE_OPPLAYER5 )
    {
        int op = npc->mode - TORIRSSERVER_NPCMODE_OPPLAYER1;

        /* Arrival is the reference's operable distance for an entity target
         * (PathingEntity.inOperableDistance -> ReachStrategy.reached, shape
         * -2): the footprints flush on a cardinal side with no wall on the
         * shared edge. `range` is the corner Chebyshev distance, which called
         * a DIAGONAL arrival and read no wall: Druidic Ritual's prison-door
         * suit ran [ai_opplayer2] on a player standing diagonally across the
         * closed door from it (seam22, build/quest_gate/s22pc_druid_probe). */
        if( !npc_player_melee_reached(npc, player) )
        {
            npc_walk_to_player(npc, player);
            return 1;
        }
        /* Cleared *before* the trigger runs, so a script that sets a new mode
         * keeps it — the same ordering the player's interaction resolver uses
         * and for the same reason. Continuous combat does not use this path:
         * combat_npc_tick fires AI_OPPLAYER2 on the attack clock instead. */
        npc->mode = TORIRSSERVER_NPCMODE_NONE;
        /* `opplayer2` is a SWING, whoever set the mode, and answers to the
         * single-way rule the handler asks itself (~npc_swing_check, the
         * first line of every [ai_opplayer2]): another npc's fight gives the
         * player up, another player's fight puts this mode back to ask again
         * next turn, and a swing that goes ahead is stamped. */
        ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_AI_OPPLAYER1 + op, npc->type, -1, slot);
        return 1;
    }
    if( npc->mode >= TORIRSSERVER_NPCMODE_APPLAYER1 && npc->mode <= TORIRSSERVER_NPCMODE_APPLAYER5 )
    {
        int op = npc->mode - TORIRSSERVER_NPCMODE_APPLAYER1;
        int size = npc->size > 0 ? npc->size : 1;
        /* The npc's own `param=attackrange` widens (or narrows) the AP reach.
         * The default is the reference's flat 10 (`PathingEntity.apRange`),
         * which is wrong in both directions for anything that states a reach:
         * Jal-MejRah's four tiles fired from ten, and the Inferno's rangers —
         * whose reach the wiki puts past the player's own maximum of ten —
         * walked to ten before firing. `> 1` and not `> 0` because 1 is the
         * unauthored default and means melee, which AP modes are not for. */
        int ap_range = TORIRSSERVER_AP_RANGE_DEFAULT;

        if( npc->def && npc->def->attackrange > 1 )
            ap_range = npc->def->attackrange;
        if( range > ap_range )
        {
            npc_walk_to_player(npc, player);
            return 1;
        }
        /* AP also requires approached LoS — cast backwards (player → npc). */
        if( !ToriRSServer_SceneApproached(
                npc->level, player->x, player->z, npc->x, npc->z, 1, 1, size, size) )
        {
            npc_walk_to_player(npc, player);
            return 1;
        }
        npc->mode = TORIRSSERVER_NPCMODE_NONE; /* see above */
        ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_AI_APPLAYER1 + op, npc->type, -1, slot);
        return 1;
    }

    /*
     * Patrol — LostCity Npc.patrolMode: queue the absolute waypoint and
     * takeStep toward it. Do not re-run naive_path each tick; that finder can
     * return the source tile on a pure cardinal approach, which left Hans one
     * tile short of every waypoint until the stuck-teleport fired.
     */
    if( npc->mode == TORIRSSERVER_NPCMODE_PATROL )
    {
        const struct ToriRSServerNpcDef* def = npc->def;
        int dest_x;
        int dest_z;

        if( !def || def->patrol_count <= 0 )
        {
            npc->mode = TORIRSSERVER_NPCMODE_NONE;
            return 0;
        }
        if( npc->patrol_index < 0 || npc->patrol_index >= def->patrol_count )
            npc->patrol_index = 0;

        dest_x = def->patrol[npc->patrol_index].x;
        dest_z = def->patrol[npc->patrol_index].z;

        if( npc->patrol_pause > 0 )
        {
            npc->patrol_pause--;
            return 1;
        }
        if( npc->x == dest_x && npc->z == dest_z )
        {
            npc->patrol_pause = def->patrol[npc->patrol_index].pause;
            npc->patrol_index = (npc->patrol_index + 1) % def->patrol_count;
            npc->stuck_counter = 0;
            dest_x = def->patrol[npc->patrol_index].x;
            dest_z = def->patrol[npc->patrol_index].z;
            if( npc->patrol_pause > 0 )
                return 1;
            /* pause was 0 — queue the next leg this tick, like LostCity. */
        }
        if( npc->waypoint_index < 0 ||
            npc->waypoints[npc->waypoint_index].x != dest_x ||
            npc->waypoints[npc->waypoint_index].z != dest_z )
            npc_queue_waypoint(npc, dest_x, dest_z);

        if( npc_take_step(npc) )
            npc->stuck_counter = 0;
        else
            npc->stuck_counter++;

        if( npc->stuck_counter >= 32 || npc->level != def->patrol[npc->patrol_index].level )
        {
            ToriRSServer_WorldNpcTeleport(
                npc, dest_x, dest_z, def->patrol[npc->patrol_index].level);
            npc->stuck_counter = 0;
        }
        return 1;
    }

    /* Anything else — the loc/obj/npc-targeted modes, which carry a
     * target this mode field has nowhere to put. Reported once per npc type so
     * a tree using one is not silently ignored. */
    {
        static unsigned char warned[1 << TORIRSSERVER_NPC_TYPE_BITS];

        if( npc->type >= 0 && npc->type < (int)(sizeof(warned) / sizeof(warned[0])) &&
            !warned[npc->type] )
        {
            warned[npc->type] = 1;
            fprintf(stderr, "torirsserver: npc mode %d is not implemented (npc %d); using none\n",
                    npc->mode, npc->type);
        }
    }
    npc->mode = TORIRSSERVER_NPCMODE_NONE;
    return 0;
}

/* One tile of idle roaming, on the xrsps/RSMod timer: an idle npc re-rolls a
 * roam every 15-30 ticks and stays inside its wander radius. */
void
advance_npcs(struct ToriRSServer* srv)
{
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];

        /* Halted by the script debugger: not even its despawn clock runs. */
        if( npc->active && TORIRSSERVER_DEBUG_HALTED(srv, npc->x, npc->z, npc->level) )
            continue;

        /*
         * An `npc_add` with a duration expires here, before anything else in
         * the phase looks at it. `ToriRSServer_WorldNpcFree` is the ordinary
         * NPC_INFO remove path — the same one a death uses — so the client
         * is told the way it is told about everything else, and the slot
         * cannot be reused before that telling has happened (see
         * docs/torirs_server_npc_slot_reap.md).
         */
        if( npc->active && npc->despawn_tick >= 0 && srv->tick >= npc->despawn_tick )
        {
            npc_set_occupancy(npc, 0);
            ToriRSServer_WorldNpcFree(srv, slot);
            continue;
        }

        /* Entity poison is a global 30-tick timer, not an AI queue. Run it
         * before npc_delay's turn gate: a delayed/frozen NPC still receives
         * poison in the reference, while death clears it in the helper. */
        ToriRSServer_CombatNpcPoisonTick(srv, slot);
        if( !npc->active || npc->death_tick >= 0 )
            continue;
        /* Removed (`npc_del`, a free) and only held so its last animation
         * ships: it takes no more turns. Its timer used to run once more,
         * after its instance was gone (a CoX scratch Muttadile read a room
         * register from nowhere). */
        if( npc->free_wanted )
            continue;

        /*
         * A timed `npc_changetype` expiring: back to `spawn_type`.
         *
         * ABOVE the `npc_delay` gate, unlike the timers and queues below it,
         * because this is not the npc taking a turn — it is a clock on what the
         * npc *is*, and it has to keep running while the npc is busy. The gate
         * skips every tick an npc spends delayed, and the npcs that transform
         * are the ones that then fight: a rock crab swings on `npc_delay`, so
         * behind the gate its 1000-tick reversion would only count the ticks
         * nobody was hitting it. That is the same starvation the queue drain's
         * comment below describes, and it is worse here — the reversion is what
         * ENDS the transformation, so it would never arrive at all for anything
         * kept permanently busy.
         *
         * `^max_32bit_int` is content's "never", and a countdown holds it: it
         * decrements toward a value it cannot reach in any session, with no
         * `tick + duration` to overflow. The loc revert table learned that one
         * the hard way (docs and `loc_reverts`).
         */
        if( npc->changetype_delay > 0 && --npc->changetype_delay == 0 )
            ToriRSServer_NpcChangeType(npc, npc->spawn_type, 0);

        /* `npc_delay` makes the reference NPC invalid for the remainder of
         * its turn (`Npc.isValid()` returns false while delayed). Its parked
         * script was offered a resume by phase_npcs immediately before this
         * loop; if the deadline is still in the future, timers, queues, hunts,
         * and modes must all wait. Letting a one-tick AI timer run here made
         * Inferno adds attack on every server tick during their four-tick
         * attack delay, eventually filling the glyph and player queues.
         *
         * The delay asked about is the one the turn BEGAN with (phase_npcs
         * takes it), not the live deadline. The reference drains the queue
         * before `processMovementInteraction` swings, so a swing ending in
         * `npc_delay(4)` still lets this turn's hits land; when the swing ran
         * first (before 2026-10-18), reading the deadline it had just moved
         * skipped the queue on every swing tick. With an
         * attackrate of 4 that was every tick the npc was not delayed, and the
         * adult dragons took no damage at all (b71, dragon.rs2). */
        {
            int delayed = npc->turn_began_tick == srv->tick ? npc->turn_began_delayed
                                                            : srv->tick < npc->delayed_until;

            if( npc->active && delayed )
                continue;
        }

        /* `Npc.processRegen`, where the reference turn runs it: past the
         * `isValid()` gate (alive, not delayed) and before the timers. */
        if( npc->active )
            ToriRSServer_CombatNpcRegenTick(srv, slot);

        /*
         * `npc_settimer` and `npc_queue`, in phase 4's own order: **timers
         * before queues**, matching `Npc.processNpc`, which calls
         * `processTimers()` and then `processQueue()`. This ran them the other
         * way round, under a comment claiming it matched the reference.
         *
         * Both dispatch by npc *type*, so an npc that changed type between
         * queueing and firing runs the new type's script — which is what
         * `npc_changetype` is for and why the script id is not stored.
         */
        if( npc->active && npc->timer_interval > 0 )
        {
            if( ++npc->timer_clock >= npc->timer_interval )
            {
                /* NO PLAYER behind a timer, as the reference's npc scripts
                 * run (ScriptRunner.init(script, npc, null)). A script's
                 * primary player is seeded from the server's binding at
                 * start, so before this a timer ran under whatever player the
                 * server had bound last -- the last client pumped on the live
                 * lane, another on scriptrun -- and every hit it dealt, every
                 * queue it armed and every retaliation it caused carried that
                 * player (2026-10-09). A timer that needs a player finds one
                 * (huntall, p_finduid). */
                struct ToriRSServerPlayer* saved = srv->active_player;

                npc->timer_clock = 0;
                ToriRSServer_WorldSetActive(srv, NULL);
                ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_AI_TIMER, npc->type, -1, slot);
                ToriRSServer_WorldSetActive(srv, saved);
            }
        }
        /*
         * The queue drain is gated on the npc not being delayed — the reference
         * only decrements while `!this.delayed` — and the comparison is against
         * the value *after* the decrement, so an npc's delay 0 and delay 1 both
         * fire on the next npc phase. A player's queue compares the value before
         * its decrement; the two conventions really do differ by one, which is
         * why it is written out here rather than shared.
         *
         * **The delay is the one this turn started with, not the one the timer
         * above just set.** `Npc.processNpc` asks once, at the top of the turn,
         * and then runs `processTimers()` and `processQueue()` unconditionally;
         * re-reading `delayed_until` here asks a second time, after an
         * `[ai_timer]` that ended in `npc_delay` has already moved it.
         *
         * That is not a rounding difference, it is starvation: every Inferno
         * monster attacks on `npc_delay(4)`, so the tick its delay expires is
         * also the tick its timer re-arms a fresh one — and the queue was never
         * drained on any other tick, because the top gate skipped those. The
         * player's melee swing ends in `npc_queue(2, $damage, 0)`
         * (combat_stats.rs2), so the queue is where *every* hit on the adds
         * lives: the entries piled up, none ever fired, and Jal-Xil took no
         * damage, showed no hitsplat and never flinched however long you hit it.
         */
        if( npc->active )
        {
            for( int i = 0; i < TORIRSSERVER_NPC_QUEUE_MAX; i++ )
            {
                if( !npc->queue[i].active )
                    continue;
                npc->queue[i].delay--;
                if( npc->queue[i].delay > 0 )
                    continue;
                npc->queue[i].active = 0;
                /* The arming player is the script's player again (see the
                 * entry's hero_pid): a valid, still-logged-in one is bound for
                 * the run and the previous binding restored after. */
                {
                    struct ToriRSServerPlayer* saved = srv->active_player;
                    int hero = npc->queue[i].hero_pid;
                    int bound = 0;

                    if( hero >= 0 && hero < TORIRSSERVER_PLAYER_MAX && srv->players[hero].active &&
                        srv->players[hero].login_generation == npc->queue[i].hero_gen )
                        ToriRSServer_WorldSetActive(srv, &srv->players[hero]);
                    else
                        /* No player armed it (an npc's script did): the entry
                         * runs with none, as the reference's npc queues do,
                         * rather than under a stale binding. */
                        ToriRSServer_WorldSetActive(srv, NULL);
                    bound = 1;
                    /* The hit this runs waits on the client for the
                     * projectile it rides, if one was sent with it. */
                    int const saved_land_cycle = srv->hit_land_cycle;
                    srv->hit_land_cycle = npc->queue[i].splat_land_cycle;
                    ToriRSServer_ScriptsRunNpcQueue(
                        srv, SS_TRIGGER_AI_QUEUE1 + (npc->queue[i].queue - 1), npc->type, slot,
                        npc->queue[i].arg, npc->queue[i].hero_deals);
                    srv->hit_land_cycle = saved_land_cycle;
                    if( bound )
                        ToriRSServer_WorldSetActive(srv, saved);
                    continue;
                }
                /* The queued value IS the script's `last_int` — `npc_queue(2,
                 * $damage, $delay)` is how one npc damages another, and
                 * `[ai_queue2]` reads it back with `last_int`. Dispatching
                 * without it dropped the argument, so every npc-to-npc hit in
                 * the tree landed for zero. Reference: `Npc.ts` sets
                 * `state.lastInt = request.lastInt` on the queued script. */
                ToriRSServer_ScriptsRunTriggerLastint(
                    srv, SS_TRIGGER_AI_QUEUE1 + (npc->queue[i].queue - 1), npc->type, -1, slot,
                    npc->queue[i].arg);
            }
        }
        /*
         * The combat swing, AFTER the timers and the queue: `Npc.processNpc`
         * runs processTimers(), processQueue(), then the movement and
         * interaction that swing. The swing used to run in phase_npcs ahead of
         * every npc's timers and queue, so a hit landing this tick landed after
         * the npc had already swung -- a flinch came a tick late -- and an
         * `npc_queue(N)` armed by the swing was decremented in the same turn
         * and fired on T+N-1 (CoX Guardians/Shamans, 2026-10-18).
         */
        if( npc->active && npc->death_tick < 0 )
            ToriRSServer_CombatNpcTick(srv, slot);
        if( !npc->active )
            continue;

        /* Publish own confrontation snapshot each turn. */
        npc->follow_x = npc->last_step_x;
        npc->follow_z = npc->last_step_z;

        /* TORIRSSERVER_FAMILIAR_DEBUG=1: one line per tick per owned npc. The
         * familiar's pursuit is a three-way handshake between a script timer,
         * a stored mode and a queued waypoint, and none of the three is
         * visible from the client — "my familiar just follows me" is the same
         * observation whether the mode never left playerfollow, the waypoint
         * never got queued, or the timer never ran. */
        if( npc->owner_gen != 0 && ToriRSServer_FamiliarDebug() )
        {
            fprintf(
                stderr,
                "familiar_dbg tick=%d slot=%d type=%d mode=%d wp=%d ct=%d "
                "ctn=%d at=%d,%d face=%d\n",
                srv->tick, slot, npc->type, npc->mode, npc->waypoint_index,
                npc->combat_target, npc->combat_target_npc, npc->x, npc->z,
                npc->face_entity);
        }

        /* Combat and death own the npc's movement. Roaming used to clear
         * step_dir here, which also wiped the step the combat mover had just
         * produced — phase 11 does that clear, once, at the right time.
         *
         * Either kind of combat target: a fight with another npc closes and
         * paces exactly like a fight with a player, so the mode machine and the
         * roam must keep out of it the same way. */
        if( npc->combat_target >= 0 || npc->combat_target_npc >= 0 ||
            npc->death_tick >= 0 )
            continue;
        if( npc_run_mode(srv, npc, slot) )
            continue;
        /*
         * A route `npc_routeapproach` queued is walked here in EVERY mode,
         * wander included, at the npc's own move speed. Under the wander
         * branch below it was taken one tile a tick and re-aimed by the 1-in-8
         * roll at a random tile round the spawn: Ba-Ba (defaultmode=wander,
         * wanderrange=5 from the generated layer, run speed) crept a tile a
         * tick toward the player and stepped back whenever the roll fired
         * (ToA, 2026-10-19). The roll itself is held off while a script keeps
         * re-asking (ToriRSServer_WorldNpcRouteApproach bumps next_roam_tick).
         */
        if( npc->mode != TORIRSSERVER_NPCMODE_WANDER ||
            (npc->waypoint_routed && npc->waypoint_index >= 0) )
        {
            /*
             * Reference `Npc.noMode()` is `this.updateMovement()`, and
             * `updateMovement` steps whenever `waypointIndex !== -1` — a
             * targetless npc still walks a waypoint a script queued with
             * `npc_walk`. Without this the opcode stores a destination nothing
             * ever reads, which is indistinguishable from the opcode being
             * missing: the Inferno's Ancestral Glyph stood in the lava and
             * TzKal-Zuk never became ready, because "ready" is the glyph
             * reaching the end of its row.
             */
            if( npc->move_speed == TORIRSSERVER_NPC_SPEED_CRAWL && npc->crawl_wait > 0 )
            {
                /* The rest is a tick of time, not a tick of walking: spent with
                 * or without a waypoint. Counted only under a waypoint, an npc
                 * whose script asks for each tile on the tick it is due (the
                 * Colosseum's solar flares, a tile every 2 ticks from add+1)
                 * spent its rest on the asking tick and stepped a tick late:
                 * +1 +4 +6 where RSProx crawls +1 +3 +5 (460 lives). */
                npc->crawl_wait--;
            }
            else if( npc->waypoint_index >= 0 && npc->move_speed == TORIRSSERVER_NPC_SPEED_CRAWL )
            {
                /* A tile every second tick, the rest tick first spent. */
                if( npc_take_step(npc) )
                {
                    npc->stuck_counter = 0;
                    npc->step_crawl = 1;
                    npc->crawl_wait = 1;
                }
                else
                    npc->stuck_counter++;
            }
            else if( npc->waypoint_index >= 0 )
            {
                if( npc_take_step(npc) )
                {
                    npc->stuck_counter = 0;
                    /*
                     * And a SECOND tile, when content asked for one.
                     *
                     * `Npc.defaultMoveSpeed()` is WALK for every npc in the
                     * reference, so this branch stepped once and there was no
                     * way to say otherwise. The Pestilent Bloat needs to run
                     * between 40% and 60% health, which is not decoration:
                     * whether a team can stay behind a pillar is a function of
                     * how fast it comes round. `npc_setmovespeed` is the
                     * switch and this is the only mover that reads it.
                     *
                     * `npc_take_step` files the second direction in `run_dir`
                     * itself, which is what NPC_INFO's two-step op encodes, so
                     * the client draws a run rather than a stutter. The guard
                     * is the route still existing: an npc that reached its
                     * waypoint on the first tile stops there instead of
                     * overshooting it.
                     */
                    if( npc->move_speed == TORIRSSERVER_NPC_SPEED_RUN && npc->waypoint_index >= 0 )
                        npc_take_step(npc);
                }
                else
                    npc->stuck_counter++;
            }
            continue;
        }
        if( npc->wander_radius <= 0 )
            continue;

        /*
         * `Npc.wanderMode` (LostCity engine/src/engine/entity/Npc.ts:715-734),
         * in its order: a 1-in-8 roll for a new destination, then the step,
         * then the stuck clock. There is NO go-home branch.
         *
         * The port used to have one: outside its radius an npc called
         * `ToriRSServer_WorldNpcWalkTo(spawn)` every tick, ungated. The
         * reference does not. A pushed npc comes back only when the same roll
         * picks it a tile inside the box around its spawn (or after the 501
         * tick teleport below). The difference is not cosmetic. Sheep Herder's
         * diseased sheep are prodded out of their box with `npc_walk`, and
         * their `[ai_timer]` puts them back in wander mode every 10..29 ticks.
         * With the homing branch, a sheep pushed one tile walked straight back
         * on the next tick, so the herd could never outpace it. Seam 13
         * measured 0 of 2 sheep herded in 220 presses.
         *
         * Drift stays bounded without that branch. Every destination the roll
         * picks is `spawn + d` with |d| <= wander_radius on each axis, and a
         * step never leaves the rectangle between the npc and its waypoint.
         * So an npc inside its box never rolls itself out, and one outside it
         * only ever walks toward it. The old comment warned that "an earlier
         * attempt that gated the whole block let an npc drift 50 tiles". That
         * attempt is not in the history, so its mechanism is unknown. But this
         * roll never aims outside the box, and the selftest "a displaced
         * wanderer drifts back only by the roll" measures the bound rather
         * than assuming it.
         *
         * `next_roam_tick` has no LostCity counterpart and it stays. A spawn,
         * a respawn (`ToriRSServer_WorldNpcRoamStagger`, 5..30 ticks) and an
         * OPNPC/OPNPCT/OPNPCU (8 ticks, "the response has had time to show")
         * park the ROLL only. A route already queued still advances below.
         * Removing it would change every talk_to in the suite, because the npc
         * could roll away while the player was still walking up to it. That
         * is a separate parity question from this branch.
         */
        /*
         * The roll QUEUES THE ROLLED TILE, and the step below walks it -- the
         * reference's `wander()` is `queueWaypoint(destX, destZ)` and
         * `wanderMode()` then calls `updateMovement()` on the same tick
         * (Npc.ts:700-721).
         *
         * This used to hand the roll to `ToriRSServer_WorldNpcWalkTo`, which
         * is the CHASE mover: it asks `SceneNaivePath` for a tile ADJACENT to
         * the target (the approach an npc wants toward a player), so a roll of
         * 3199,3175 from 3198,3175 queued 3197,3175 -- a tile beside or past
         * the one rolled, and sometimes outside the box. The parity2c pass
         * measured it walking the giant frog (spawn 3203,3174, radius 5) to
         * 3197,3175 once an unrelated spawn row reshuffled the world's RNG,
         * and seam21 reproduced that on HEAD (selftest 14 -> 21 FAIL; 14
         * with this change). The waypoint is the rolled
         * tile itself, so a wanderer can never leave the box the roll draws.
         */
        if( srv->tick >= npc->next_roam_tick && (!npc->def || npc->def->moverestrict != 5) &&
            next_random(&npc->random) % 8u == 0u )
        {
            /* The npc's OWN stream (see `struct ToriRSServerRandomStream`):
             * this runs for every wanderer every tick, and on the world stream
             * it made each npc's walk a function of how many npcs were ahead
             * of it in the pool. */
            int dest_x = npc->spawn_x + npc_wander_offset(npc, npc->wander_radius);
            int dest_z = npc->spawn_z + npc_wander_offset(npc, npc->wander_radius);
            if( dest_x != npc->x || dest_z != npc->z )
                npc_queue_waypoint(npc, dest_x, dest_z);
        }
        if( npc->waypoint_index >= 0 )
        {
            if( npc_take_step(npc) )
                npc->stuck_counter = 0;
            else
                npc->stuck_counter++;
        }
        else
            npc->stuck_counter++;

        /* stuck_counter > 500 → teleport to spawn (LostCity wanderMode). */
        if( npc->stuck_counter > 500 )
        {
            if( npc->x != npc->spawn_x || npc->z != npc->spawn_z ||
                npc->level != npc->spawn_level )
            {
                ToriRSServer_WorldNpcTeleport(
                    npc, npc->spawn_x, npc->spawn_z, npc->spawn_level);
            }
            npc->stuck_counter = 0;
        }
    }

    /*
     * THE FREEZE MELTS AT THE END OF THE PHASE, after every npc has had its
     * step, so `npc_freeze(n)` is n ticks standing still: Blert's Maiden
     * crabs stand exactly 32 ticks under a plain Ice Barrage (41 of 41 Kodai,
     * 9 of 9 Nightmare staff) and 35 under the accursed sceptre's (234 of
     * 234), still from the tick after the cast and stepping on cast + 33.
     * Melted at the top of the npc's turn, as it was, the step it gated read
     * the value after the decrement and a barrage held 31. A pass of its own
     * because the turn above has a dozen ways to `continue` past its step, and
     * an npc with no route still has to thaw. A frozen npc still runs its
     * queues and fights: a freeze stops movement only.
     */
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];

        if( !npc->active )
            continue;
        if( npc->frozen_ticks > 0 )
        {
            npc->frozen_ticks--;
            if( npc->frozen_ticks == 0 )
                npc->freeze_immune_ticks = TORIRSSERVER_FREEZE_IMMUNITY_TICKS;
        }
        else if( npc->freeze_immune_ticks > 0 )
            npc->freeze_immune_ticks--;
    }
}

/* ------------------------------------------------------------------ */
/* Ground objs                                                         */
/* ------------------------------------------------------------------ */

/*
 * Objs on the floor.
 *
 * Two kinds, and the distinction is LostCity's: a *spawn* comes from a
 * `.spawn` file's `==== OBJ ====` section and comes back on a timer after it is taken;
 * a *drop* is left by a kill and expires. Collapsing the two would mean either
 * a world that empties permanently or loot that never goes away.
 *
 * The client is told about one only while it is within the scene, and told
 * again after a rebuild — REBUILD_NORMAL resets its zones, so `sent` is
 * cleared there rather than being trusted across it.
 */

static int
world_obj_add(
    struct ToriRSServer* srv,
    int obj_id,
    int count,
    int x,
    int z,
    int level,
    int duration,
    int receiver_pid,
    int private_ticks,
    enum ToriRSServerGroundOwner owner_kind,
    int64_t owner_name37)
{
    if( obj_id < 0 || count <= 0 )
        return -1;
    if( owner_kind != TORIRSSERVER_GROUND_OWNER_PLAYER )
        owner_name37 = 0;

    /* Stack onto an existing pile of the same obj. A stackable obj has to
     * merge — three separate coin piles on one tile is not a thing the client
     * can draw — and merging a non-stackable one is wrong, so the count is
     * only combined when the cache says it stacks. Never across owners: a
     * stranger's coins merged into an ironman's own pile would be theirs to
     * take. */
    if( receiver_pid < 0 && ToriRSServer_ObjInfo(obj_id)->stackable )
    {
        for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
        {
            struct ToriRSServerGroundObj* obj = &srv->ground[i];

            if( !obj->active || obj->obj_id != obj_id || obj->x != x || obj->z != z ||
                obj->level != level )
                continue;
            if( obj->owner_kind != owner_kind || obj->owner_name37 != owner_name37 )
                continue;
            {
                int old_count = obj->count;

                obj->count += count;
                /* OBJ_COUNT says old->new in one packet, which is what the
                 * client's stack merge wants. This used to forget the obj on
                 * every client so phase 8 would re-add it, which was a whole
                 * OBJ_ADD to say a number changed. */
                ToriRSServer_ZoneObjCounted(srv, i, old_count, obj->count);
            }
            return i;
        }
    }

    for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
    {
        struct ToriRSServerGroundObj* obj = &srv->ground[i];
        int generation;

        if( obj->active )
            continue;
        /* A taken map spawn waiting to come back still owns its slot. */
        if( obj->respawn_tick >= 0 )
            continue;
        /* Before the memset, while the slot is still inactive and still carries
         * the zone it was last filed under: a slot freed and reused inside one
         * tick would otherwise stay in the old zone's list forever. */
        ToriRSServer_ZoneObjRefile(srv, i);
        /* Survives the memset, and must: it is what tells a script holding this
         * slot that the obj it was holding is not the one here now. */
        generation = obj->generation + 1;
        memset(obj, 0, sizeof(*obj));
        obj->generation = generation;
        obj->active = 1;
        obj->obj_id = obj_id;
        obj->count = count;
        obj->x = x;
        obj->z = z;
        obj->level = level;
        obj->despawn_tick = duration > 0 ? srv->tick + duration : -1;
        obj->respawn_tick = -1;
        obj->is_spawn = duration < 0;
        obj->receiver_pid = receiver_pid;
        obj->public_tick = receiver_pid >= 0 && private_ticks > 0
                         ? srv->tick + private_ticks : -1;
        obj->owner_kind = owner_kind;
        obj->owner_name37 = owner_name37;
        ToriRSServer_ZoneObjRefile(srv, i);
        ToriRSServer_ZoneObjAdded(srv, i);
        return i;
    }
    return -1;
}

int
ToriRSServer_WorldObjAdd(
    struct ToriRSServer* srv,
    int obj_id,
    int count,
    int x,
    int z,
    int level,
    int duration)
{
    return ToriRSServer_WorldObjAddOwned(srv, TORIRSSERVER_GROUND_OWNER_NONE, 0, obj_id, count,
                                         x, z, level, duration);
}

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
    int duration)
{
    int slot = world_obj_add(srv, obj_id, count, x, z, level, duration, -1, 0, owner_kind,
                             owner_name37);

    if( slot >= 0 )
        ToriRSServer_TicklogObjAdd(srv, ToriRSServer_CoordPack(level, x, z), obj_id, count, duration,
                                   -1);
    return slot;
}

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
    int private_ticks)
{
    int slot;

    assert(owner);
    if( private_ticks <= 0 )
        return ToriRSServer_WorldObjAddOwned(srv, TORIRSSERVER_GROUND_OWNER_PLAYER, owner->name37,
                                             obj_id, count, x, z, level, duration);
    slot = world_obj_add(srv, obj_id, count, x, z, level, duration, owner->pid, private_ticks,
                         TORIRSSERVER_GROUND_OWNER_PLAYER, owner->name37);
    if( slot >= 0 )
        ToriRSServer_TicklogObjAdd(srv, ToriRSServer_CoordPack(level, x, z), obj_id, count, duration,
                                   owner->pid);
    return slot;
}

int
ToriRSServer_WorldGroundVisibleTo(
    const struct ToriRSServer* srv,
    int slot,
    int pid)
{
    const struct ToriRSServerGroundObj* obj;

    /* A slot outside the table is a caller bug, not a hidden pile. Returning 0
     * for one reads as "you cannot see it", which is what every caller here
     * does with a false: skip the obj, refuse the take, drop it out of the zone
     * flush. The bad index would have shown up as an obj that silently never
     * appears. `torirs_server_zone.c` already indexes `srv->ground[zone->objs[i]]`
     * one line above its call, so the guard was not protecting that path
     * either -- it was only hiding it here. */
    assert(srv);
    assert(slot >= 0);
    assert(slot < TORIRSSERVER_GROUND_MAX);
    obj = &srv->ground[slot];
    return obj->active && (obj->receiver_pid < 0 || obj->receiver_pid == pid);
}

int
ToriRSServer_WorldGroundIronmanBlocked(
    const struct ToriRSServer* srv,
    int slot,
    const struct ToriRSServerPlayer* player)
{
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();
    const struct ToriRSServerGroundObj* obj;

    assert(srv);
    assert(slot >= 0);
    assert(slot < TORIRSSERVER_GROUND_MAX);
    assert(player);
    obj = &srv->ground[slot];
    if( ids->varbit_ironman < 0 || ToriRSServer_VarbitGet(player, ids->varbit_ironman) == 0 )
        return 0;
    if( obj->owner_kind == TORIRSSERVER_GROUND_OWNER_CONTESTED )
        return 1;
    return obj->owner_kind == TORIRSSERVER_GROUND_OWNER_PLAYER &&
           obj->owner_name37 != player->name37;
}

/*
 * Take a ground obj out of the world and tell the zone it is gone.
 *
 * This used to be `ground_withdraw`, which walked the player pool and sent an
 * OBJ_DEL to everyone whose `ground_sent[slot]` flag was set. It is one queued
 * event now: the zone knows who is standing in it and the flush in phase 10
 * decides who hears about it, which is the same answer without the server
 * keeping a bit per obj per client.
 */
void
ground_clear(
    struct ToriRSServer* srv,
    int slot)
{
    struct ToriRSServerGroundObj* obj = &srv->ground[slot];

    if( !obj->active )
        return;
    /* Queue the event while the obj is still filed in its zone — the event is
     * addressed to the zone the obj is *in*, and unfiling first would address
     * it to nowhere. */
    ToriRSServer_ZoneObjRemoved(srv, slot);
    obj->active = 0;
    ToriRSServer_ZoneObjRefile(srv, slot);
}

/*
 * `flush_ground` was here.
 *
 * It ran per player, over all 256 ground slots, every tick, comparing each obj
 * against `ToriRSServer_SceneContains` and a per-player `ground_sent[]` bitmap.
 * Everything it did is now a property of zones: whether a client holds a zone
 * is one set membership test, the objs in that zone are a list, and a client
 * that has just been handed one is caught up by `write_state` in
 * torirs_server_zone.c. See torirs_server_zone.h.
 */

/** The world half: expire drops and bring taken spawns back. Once a tick, for
 *  everybody, before phase 10 flushes the zones. */
static void
ground_tick(struct ToriRSServer* srv)
{
    for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
    {
        struct ToriRSServerGroundObj* obj = &srv->ground[i];

        /* Halted by the script debugger: a drop's clocks wait, so it neither
         * turns public nor vanishes while the zone is stopped. */
        if( (obj->active || obj->respawn_tick >= 0) &&
            TORIRSSERVER_DEBUG_HALTED(srv, obj->x, obj->z, obj->level) )
        {
            ToriRSServer_DebugFreezeClock(srv, &obj->respawn_tick);
            ToriRSServer_DebugFreezeClock(srv, &obj->public_tick);
            ToriRSServer_DebugFreezeClock(srv, &obj->despawn_tick);
            continue;
        }
        if( !obj->active )
        {
            /* A taken spawn comes back where it was. */
            if( obj->respawn_tick >= 0 && srv->tick >= obj->respawn_tick )
            {
                obj->active = 1;
                obj->respawn_tick = -1;
                /* A new entity, not the old one resuming: the reference
                 * constructs a fresh `Obj`, and a script still holding the
                 * taken one must not silently start acting on this. */
                obj->generation++;
                ToriRSServer_ZoneObjRefile(srv, i);
                ToriRSServer_ZoneObjAdded(srv, i);
            }
            continue;
        }
        if( obj->receiver_pid >= 0 && obj->public_tick >= 0 && srv->tick >= obj->public_tick )
        {
            /* The owner has a private pile on the client already. Remove that
             * view first, then publish a normal zone add to everyone so it
             * cannot become a duplicate stack for the owner. */
            ToriRSServer_ZoneObjRemoved(srv, i);
            obj->receiver_pid = -1;
            obj->public_tick = -1;
            ToriRSServer_ZoneObjAdded(srv, i);
        }
        if( obj->despawn_tick >= 0 && srv->tick >= obj->despawn_tick )
            ground_clear(srv, i);
    }
}

/*
 * Remove a ground obj, telling every client that has it and arming its respawn
 * if it was a map spawn.
 *
 * This is `World.removeObj(obj, duration)` with one substitution, and the
 * substitution predates this function's export: the reference's duration is
 * `ObjType.respawnrate`, a *per-obj* server-band field that this tree has no
 * decoder and no `fields/obj.ini` row for. `^lootdrop_duration` — content's
 * own constant, resolved through `ToriRSServer_Ids()` — stands in for all of them.
 * Both of the reference's callers (`OBJ_DEL`, and `OBJ_TAKEITEM`'s removal
 * half) reduce to exactly this here, because `removeObj` ignores its duration
 * entirely unless the obj is a RESPAWN one.
 *
 * Exported so the `obj_*` opcodes remove a pile the same way the engine does.
 * The `ground_clear`-first ordering is load-bearing and is stated there.
 */
void
ToriRSServer_WorldGroundTake(
    struct ToriRSServer* srv,
    int slot)
{
    struct ToriRSServerGroundObj* obj;

    if( slot < 0 || slot >= TORIRSSERVER_GROUND_MAX )
        return;
    obj = &srv->ground[slot];
    ground_clear(srv, slot);
    obj->respawn_tick = obj->is_spawn ? srv->tick + ToriRSServer_Ids()->lootdrop_duration : -1;
}

int
ToriRSServer_WorldGroundFind(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* viewer,
    int x,
    int z,
    int level,
    int obj_id)
{
    assert(srv);
    assert(viewer);
    for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
    {
        const struct ToriRSServerGroundObj* obj = &srv->ground[i];

        if( !ToriRSServer_WorldGroundVisibleTo(srv, i, viewer->pid) ||
            obj->obj_id != obj_id )
            continue;
        if( obj->x != x || obj->z != z || obj->level != level )
            continue;
        return i;
    }
    return -1;
}

/*
 * The handle, and why it is not just the slot.
 *
 * TORIRSSERVER_GROUND_MAX is 4096, so thirteen bits carry `slot + 1` and everything
 * above is the slot's generation. The generation is what makes the handle name
 * an *obj* rather than an *index*: a script that suspends between `obj_find`
 * and `obj_takeitem` resumes into a world where its pile may have been taken
 * and the slot handed to somebody else's drop, and an index would resolve to
 * that drop with nothing failing.
 *
 * This was 9 bits when the pool was 256, and the assertion below is what said
 * so when the pool grew to hold the world's 2,256 obj spawns. Widening the slot
 * field narrows the generation, and the narrow case is the one that matters:
 * `intptr_t` is 32 bits under emscripten, which leaves 19 bits — half a million
 * take-and-respawn cycles on a single slot before a handle can repeat, against
 * a spawn that respawns on a timer measured in ticks.
 */
#define TORIRSSERVER_OBJ_HANDLE_SLOT_BITS 13

/* `slot + 1` has to fit under the generation, or two different objs can share a
 * handle and the identity check silently stops checking. */
typedef char ToriRSServer_ObjHandleSlotFits
    [(TORIRSSERVER_GROUND_MAX + 1) <= (1 << TORIRSSERVER_OBJ_HANDLE_SLOT_BITS) ? 1 : -1];

intptr_t
ToriRSServer_WorldObjHandle(
    struct ToriRSServer* srv,
    int slot)
{
    if( slot < 0 || slot >= TORIRSSERVER_GROUND_MAX )
        return 0;
    return (intptr_t)(((intptr_t)srv->ground[slot].generation
                       << TORIRSSERVER_OBJ_HANDLE_SLOT_BITS) |
                      (intptr_t)(slot + 1));
}

int
ToriRSServer_WorldGroundSlot(
    struct ToriRSServer* srv,
    intptr_t handle)
{
    int slot = (int)(handle & ((1 << TORIRSSERVER_OBJ_HANDLE_SLOT_BITS) - 1)) - 1;

    if( slot < 0 || slot >= TORIRSSERVER_GROUND_MAX )
        return -1;
    if( !srv->ground[slot].active )
        return -1;
    if( handle != ToriRSServer_WorldObjHandle(srv, slot) )
        return -1;
    return slot;
}

/* ------------------------------------------------------------------ */
/* Client packet handlers                                              */
/* ------------------------------------------------------------------ */

/*
 * The vessel this player is navigating, or NULL — the ONE place the helm
 * handle is trusted. Vessel slot handles recycle (that is what
 * ToriRSServerVessel::serial exists for), so a bare VesselGet on the stored
 * handle can come to name a DIFFERENT hull spawned into the freed slot; a
 * serial mismatch here means the navigated hull died, and the helm silently
 * ends instead of steering a stranger's boat. Clears the handle on the way
 * out so later ticks skip the lookup.
 */
static struct ToriRSServerVessel*
player_helm_vessel(struct ToriRSServer* srv, struct ToriRSServerPlayer* player)
{
    struct ToriRSServerVessel* vessel;

    assert(srv);
    assert(player);
    if( player->navigating_vessel == 0 )
        return NULL;
    vessel = ToriRSServer_VesselGet(srv, player->navigating_vessel);
    if( !vessel || vessel->serial != player->navigating_vessel_serial ||
        !ToriRSServer_VesselCanNavigate(srv, player, vessel) )
    {
        player->navigating_vessel = 0;
        return NULL;
    }
    return vessel;
}

/* A captain can give bearings while an assigned crewmate handles the helm.
 * The roster alone is insufficient: validate the retained actor generation
 * and its actual deck membership, so dead/despawned crew grants no control. */
int
ToriRSServer_VesselPlayerControlAllowed(struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player, struct ToriRSServerVessel* vessel, int sails)
{
    assert(srv);
    assert(player);
    assert(vessel);
    if( ToriRSServer_VesselAtTile(srv,player->x,player->z)!=vessel ||
        ToriRSServer_MapInstanceVarGet(vessel->instance,110) ) return 0;
    if( !ToriRSServer_VesselCanNavigate(srv, player, vessel) ) return 0;
    /* All three player-boat DB rows in revision239 declare combined navigation,
     * and so does sailing_boat_will_anne (config 4, Pandemonium's intro boat). */
    int combined=vessel->config_id>=1 && vessel->config_id<=4;
    if( player_helm_vessel(srv,player)==vessel && (!sails || combined) ) return 1;
    if( vessel->owner_uid!=player->pid+1 ) return 0;
    for( int slot=0; slot<5; ++slot )
    {
        char key[64];
        snprintf(key,sizeof(key),"sailing_sidepanel_crew_slot_%d_position",slot+1);
        int duty=ToriRSServer_ContentVarSymbol(TORIRSSERVER_PACK_VARBIT,key);
        int position=duty>=0 ? ToriRSServer_VarbitGet(player,duty) : 0;
        if( sails ? (position!=2 && !(combined && (position==3 || position==4))) :
                    (position!=3 && !(combined && position==4)) ) continue;
        snprintf(key,sizeof(key),"sailing_sidepanel_crew_slot_%d",slot+1);
        int roster=ToriRSServer_ContentVarSymbol(TORIRSSERVER_PACK_VARBIT,key);
        if( roster<0 || ToriRSServer_VarbitGet(player,roster)==0 ) continue;
        uint32_t retained=(uint32_t)ToriRSServer_MapInstanceVarGet(vessel->instance,112+slot);
        if( !retained ) continue;
        uint32_t uid=retained-1;
        unsigned npc_slot=uid&0xffffu;
        unsigned generation=uid>>16;
        if( npc_slot>=TORIRSSERVER_NPC_MAX || !generation ) continue;
        struct ToriRSServerNpc* npc=&srv->npcs[npc_slot];
        if( npc->active && npc->generation==generation && npc->hitpoints>0 &&
            ToriRSServer_VesselAtTile(srv,npc->x,npc->z)==vessel ) return 1;
    }
    return 0;
}

static struct ToriRSServerVessel*
player_crew_helm_vessel(struct ToriRSServer* srv, struct ToriRSServerPlayer* player)
{
    struct ToriRSServerVessel* vessel=ToriRSServer_VesselAtTile(srv,player->x,player->z);
    return vessel && ToriRSServer_VesselPlayerControlAllowed(srv,player,vessel,0) ? vessel : NULL;
}

/*
 * MOVE_GAMECLICK / MOVE_MINIMAPCLICK.
 *
 * osrs230 MOVE_GAMECLICK is a fixed 5-byte destination body
 * (keyCombination, x, z) with no waypoints — the server owns the route.
 * Minimap still uses the classic start + signed (dx,dz) pairs plus a
 * 14-byte anti-cheat trailer (subtracted before counting waypoints).
 * If a LostCity-era client still sends intermediate waypoints, the last
 * one is the destination and we re-path from the player.
 */
static void
handle_move(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len,
    int trailer_len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct RsprotBuf buf;
    int ctrl;
    int start_x;
    int start_z;
    int waypoints;
    int dest_x;
    int dest_z;
    int dx_sw;
    int dz_sw;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    ctrl = rsprot_g1(&buf);
    start_x = rsprot_g2_12(&buf);
    start_z = rsprot_g2_12(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;

    /*
     * Ctrl held on a move request turns run mode ON and leaves it on, the way
     * a ctrl-click does in OldSchool. It is deliberately not a mirror of the
     * flag: the client sends 0 on every ordinary click, so assigning it would
     * mean the next plain click silently switched running back off.
     *
     * `running` itself is decided per tick in advance_player, because the
     * energy can run out between here and the step that spends it.
     */
    if( ctrl && !player->run_toggle )
    {
        player->run_toggle = 1;
        ToriRSServer_WorldSetVarp(srv, ToriRSServer_WorldVarp("varp_option_run"), 1);
    }

    /*
     * At the helm, a click is a STEERING order, not a walk (docs/SAILING.md
     * §7 — the launch model's heading selector: the white arrow follows the
     * cursor and a click sets the boat's direction; the boat turns toward it
     * and translates only once the sails are set). Root clicks name ocean
     * tiles; a picked deck names its off-map staging instance. Transform a
     * deck destination through the vessel that owns it before taking its
     * bearing, including when another vessel's deck was clicked.
     */
    if( player->navigating_vessel != 0 )
    {
        struct ToriRSServerVessel* vessel = player_helm_vessel(srv, player);

        if( vessel )
        {
            int target_fine_x = start_x * 128 + 64;
            int target_fine_z = start_z * 128 + 64;
            struct ToriRSServerVessel* target_deck =
                ToriRSServer_VesselAtTile(srv, start_x, start_z);
            int heading;

            if( target_deck )
                ToriRSServer_VesselDeckTileToRoot(
                    target_deck, start_x, start_z, &target_fine_x, &target_fine_z);
            /* An exact click on the rotation pivot has no bearing. Preserve
             * fine units: boats move in quarter tiles, so rounding the hull
             * to a whole tile here changes the heading near sector edges. */
            if( target_fine_x == vessel->fine_x && target_fine_z == vessel->fine_z )
                return;
            heading =
                ToriRSServer_VesselHeadingToward(
                    target_fine_x - vessel->fine_x, target_fine_z - vessel->fine_z);
            ToriRSServer_VesselSetHeading(vessel, heading);
            if( srv->verbose )
                fprintf(
                    stderr,
                    "torirsserver: <- MOVE as steering: click %d,%d hull fine %d,%d "
                    "-> heading %d/16\n",
                    start_x, start_z, vessel->fine_x, vessel->fine_z, heading);
            return;
        }
        /* The hull is gone (helm_vessel cleared the handle); fall through to
         * an ordinary walk. */
    }

    /* Reference MoveClickHandler: reject clicks whose first waypoint is more
     * than a scene away from the player. A RIDER's feet are pool tiles a
     * continent from any root click — the sanity distance is measured from
     * their PROJECTED position (the reach seam), or every shore click would
     * be refused before the walk-to-the-rail reinterpretation below. */
    {
        int sanity_x;
        int sanity_z;

        ToriRSServer_PlayerReachTile(srv, player, start_x, start_z, &sanity_x, &sanity_z);
        dx_sw = start_x - sanity_x;
        dz_sw = start_z - sanity_z;
    }
    if( dx_sw < 0 )
        dx_sw = -dx_sw;
    if( dz_sw < 0 )
        dz_sw = -dz_sw;
    if( dx_sw > 104 || dz_sw > 104 )
    {
        player->clear_map_flag = 1;
        steps_clear(player);
        player->dest_x = -1;
        player->dest_z = -1;
        return;
    }

    /* Walking somewhere is a new interaction, and a new interaction ends the
     * old one. Without this the player keeps swinging at whatever they were
     * fighting the moment they get back in range, and — more visibly — keeps
     * *facing* it the whole way there. The same argument retires a pending
     * op: clicking the ground half way to a door means you changed your mind,
     * and a door that opens when you happen to walk past it later is worse than
     * one that does not open at all.
     *
     * An open dialogue goes with them, which is the same rule seen from the
     * other side: the conversation *is* the interaction, so walking off while
     * an npc is mid-sentence has to end it. Leaving it up wedged the player's
     * one script slot as well as the screen — every later trigger that wanted
     * to park hit "dropping a script that suspended while another waits", so a
     * single unfinished chat quietly disabled every dialogue after it. */
    ToriRSServer_WorldClearPendingAction(srv);

    dest_x = start_x;
    dest_z = start_z;
    waypoints = (len - 5 - trailer_len) / 2;
    if( waypoints < 0 )
        waypoints = 0;
    for( int i = 0; i < waypoints; i++ )
    {
        int dx = rsprot_g1s(&buf);
        int dz = rsprot_g1s(&buf);
        if( !rsprot_buf_ok(&buf) )
            break;
        dest_x = start_x + dx;
        dest_z = start_z + dz;
    }

    /* The walk's destination in the tick log (trigger -1, the packed tile as
     * the type, ctrl as the slot): a lane comparison saw two lanes' raiders
     * split by a tile with every op input and every server row equal, and no
     * row that named where either had been sent. */
    ToriRSServer_TicklogInput(
        srv, player, -1, (player->level << 28) | (dest_x << 14) | dest_z, ctrl, "[move]");

    /* Same-tile click: clear the route (reference sets allowRepath NONE). */
    if( waypoints == 0 && start_x == player->x && start_z == player->z )
    {
        steps_clear(player);
        player->dest_x = -1;
        player->dest_z = -1;
        player->clear_map_flag = 1;
        return;
    }

    /* A rider clicking OFF the deck (and not at the helm — steering already
     * returned above): the root tile is unreachable across the gunwale, so
     * walk as close as the deck allows — the deck tile whose projection is
     * nearest the click. The root's own move-near rule, in deck space. */
    {
        struct ToriRSServerVessel* deck =
            ToriRSServer_VesselAtTile(srv, player->x, player->z);

        if( deck && ToriRSServer_VesselAtTile(srv, dest_x, dest_z) != deck )
            vessel_closest_deck_tile(deck, dest_x, dest_z, &dest_x, &dest_z);
    }

    ToriRSServer_WorldWalkTo(srv, dest_x, dest_z);
    /* A click is what dodges inside a `p_dodgewindow`, here, before any
     * hazard this tick is judged; a route already being walked is not. */
    player_dodge(srv, player);

    if( srv->verbose )
        fprintf(
            stderr,
            "torirsserver: <- MOVE ctrl=%d start=%d,%d waypoints=%d wp_idx=%d dest=%d,%d\n",
            ctrl,
            start_x,
            start_z,
            waypoints,
            player->waypoint_index,
            player->dest_x,
            player->dest_z);
}

/** Is this component one of the bank's two item grids? Those are the only
 *  components whose `slot` does not index the backpack. */
static int
bank_component(int component)
{
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();

    return component == ids->com_bankmain_items || component == ids->com_bankside_items;
}

/* OPHELD<n>: p2 objId, p2 slot, p4 componentId. `n` is the 1-based index into
 * the item's inventory ops, so the server can tell "Wear" from "Drop" instead
 * of guessing from the item type.
 *
 * `component` is the packed (interface << 16) | child uid of the container the
 * cell belongs to — 149:0 for the backpack, 387:15..25 for a worn slot — and
 * `slot` the sub id inside it (rsprot If3Button.combinedId / .sub). The
 * backpack's sub id IS the inventory slot; the worn tab's is not, so that side
 * goes through ToriRSServer_EquipmentWornSlot. */
void
handle_worn_inv_button(
    struct ToriRSServer* srv,
    int component,
    int op_num)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int worn = ToriRSServer_EquipmentWornSlot(component);
    const char* com_name;
    int result;
    int trigger;

    if( worn < 0 || op_num < 1 || op_num > 5 )
        return;

    /*
     * IF_BUTTONX is the only rev-239 callback for a worn-slot action.  The
     * golden RuneLite client writes its object field as 0xffff for these
     * static IF3 leaves, so object presence cannot select the old OPHELD path.
     * The component is the enduring address: content binds
     * [inv_buttonN,wornitems:slotN] and its enum resolves that component back
     * to the worn container slot.
     */
    player->last_slot = worn;
    player->last_com = component;
    player->last_verb = op_num;
    trigger = SS_TRIGGER_INV_BUTTON1 + (op_num - 1);
    result = ToriRSServer_ScriptsRunTrigger(srv, trigger, component, -1, -1);
    if( result == TORIRSSERVER_TRIGGER_NONE &&
        (com_name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_COMPONENT, component)) )
    {
        char name[192];
        const struct SSVM_Script* script;

        snprintf(name, sizeof(name), "[inv_button%d,%s]", op_num, com_name);
        script = srv->scripts_ok ? SSVM_ProviderGetByName(srv->scripts, name) : NULL;
        if( script )
            result = ToriRSServer_ScriptsRunHook(srv, script, NULL, 0)
                         ? TORIRSSERVER_TRIGGER_RAN
                         : TORIRSSERVER_TRIGGER_FAILED;
    }
    /*
     * Nothing bound the component itself — fall through to the same
     * obj-based [opheldN,name] dispatch the backpack path uses (above), so
     * content only has to bind an item's Check/Revert/etc once and it fires
     * whether the item is clicked from the backpack or the worn tab. Op1 is
     * excluded: the worn tab's slot-0 op is always Remove regardless of what
     * the objtype's own op1 label says (see the unequip_slot fallback
     * below), so re-dispatching it by obj id could hijack that with an
     * unrelated `[opheld1,obj]` binding meant for backpack context.
     *
     * Before this, `[opheld3,dodgy_necklace]`, `[opheld4,ibanstaff]`, every
     * crystal item's `[opheld3,...]` Check, and any other worn charged
     * item's Check/Revert/Dismantle bindings were unreachable while worn —
     * `handle_worn_inv_button` never tried anything past the per-slot
     * component binding, so clicking Check on an equipped item silently hit
     * the engine's "nothing bound this" fallback every time. docs/
     * ITEM_CHARGES_PLAN.md's charged items are typically worn when checked,
     * which is exactly the case this was breaking.
     */
    if( result == TORIRSSERVER_TRIGGER_NONE && op_num >= 2 )
    {
        int worn_obj_id = player->worn[worn].obj_id;
        if( worn_obj_id > 0 )
        {
            const struct ToriRSServerObjInfo* worn_info = ToriRSServer_ObjInfo(worn_obj_id);
            player->last_item = worn_obj_id;
            result = ToriRSServer_ScriptsRunTrigger(
                srv, SS_TRIGGER_OPHELD1 + (op_num - 1), worn_obj_id,
                worn_info->category > 0 ? worn_info->category : -1, -1);
        }
    }
    if( result == TORIRSSERVER_TRIGGER_NONE && op_num == 1 )
        unequip_slot(srv, worn);
}

/*
 * A canonical body's length (wire/core/wire_in.h). Every body a handler below
 * reads was written by a wire_in writer -- a revision's translate, which has
 * already refused a socket's malformed bytes, or an in-process caller (the
 * bots, the selftest, a content test). A body of another length is that
 * writer's bug, so it stops here instead of being dropped as a lagged click.
 */
#define CANONICAL_BODY(len, expected)                                                              \
    do                                                                                             \
    {                                                                                              \
        assert((len) == (expected));                                                               \
    } while( 0 )

static void
handle_opheld(
    struct ToriRSServer* srv,
    int op_num,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct RsprotBuf buf;
    int obj_id;
    int slot;
    int component;
    const struct ToriRSServerObjInfo* info;
    const char* verb;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 10);
    obj_id = rsprot_g4_1234(&buf);
    slot = rsprot_g2_12(&buf);
    component = rsprot_g4_1234(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;

    /* Worn tab actions are INV_BUTTON triggers, not ObjType actions. Do this
     * before reading obj metadata: rev239's IF_BUTTONX route may carry the
     * no-item sentinel for a static worn-slot leaf. */
    if( ToriRSServer_EquipmentWornSlot(component) >= 0 )
    {
        handle_worn_inv_button(srv, component, op_num);
        return;
    }

    info = ToriRSServer_ObjInfo(obj_id);
    verb = (op_num >= 1 && op_num <= 5) ? info->if_ops[op_num - 1] : NULL;
    if( srv->verbose )
        fprintf(
            stderr,
            "torirsserver: <- OPHELD%d obj=%d (%s) slot=%d com=%d|%d verb=%s\n",
            op_num,
            obj_id,
            info->name,
            slot,
            (component >> 16) & 0xffff,
            component & 0xffff,
            verb ? verb : "-");

    /*
     * The bank's two grids answer on the same packet, and they are not the
     * backpack: `slot` there indexes container 95 (or the side panel's copy of
     * the backpack), and `component` is what says which. Content gets first
     * refusal through the [inv_button<n>] trigger; the bank's own router is a
     * declared engine fallback (TORIRSSERVER_FALLBACK_INV_BUTTON) rather than the
     * unconditional else it used to be.
     */
    if( bank_component(component) )
    {
        player->last_slot = slot;
        player->last_com = component;
        if( ToriRSServer_ScriptsFallback(
                srv, TORIRSSERVER_FALLBACK_INV_BUTTON,
                ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_INV_BUTTON1 + (op_num - 1),
                                            component, -1, -1)) )
            ToriRSServer_BankHandleButton(srv, component, slot, obj_id, op_num);
        return;
    }

    /*
     * Any other grid that is not the backpack (a bank or shop the content
     * draws itself, as the OS1 world's bank is): INV_BUTTON<n> from it is the
     * component's op, so [inv_button<n>,<com>] answers first. Only when
     * nothing is bound does it fall through to the obj's own [opheld<n>],
     * which is what an IF1 grid that mirrors the backpack wants.
     */
    if( component != ToriRSServer_Ids()->com_inventory_items )
    {
        player->last_slot = slot;
        player->last_com = component;
        if( ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_INV_BUTTON1 + (op_num - 1), component,
                                           -1, -1) != TORIRSSERVER_TRIGGER_NONE )
            return;
    }

    if( slot < 0 || slot >= TORIRSSERVER_INV_SLOTS || player->inv[slot].obj_id != obj_id )
        return;

    /*
     * Every backpack op is an interruption: eat, drink, wield, rub, drop. It
     * ends the interaction whether the player is still walking to the target
     * or already fighting it, and it leaves the walk queue alone, so eating
     * while running keeps running (osrs-docs entity-interactions: "All item
     * interactions within inventory"; rsmod HeldOpScript clearPendingAction;
     * Kronos Consumable resetActions(..., resetCombat=true)). Melee PvM hides
     * it because auto-retaliate re-engages a tick after the next hit lands
     * (combat.rs2 `[queue,playerhit_n_retaliate]`); with it off the player
     * stands idle until they click again.
     *
     * The two routes above are exempt and stay above this line: a worn-tab op
     * does not interrupt in OSRS, and the bank's grids are not the backpack.
     * The stale-click check stays above it too, so a packet naming an item
     * that is no longer in the slot clears nothing. Packets are handled in
     * arrival order, so an eat followed by an attack in the same tick leaves
     * the attack standing: this clear runs, then OPNPC sets a new interaction.
     */
    ToriRSServer_WorldClearPendingAction(srv);

    /*
     * Content first, exactly as OPNPC and OPLOC do it.
     *
     * The obj record's own `category` is the second key, which is what lets
     * `[opheld1,_bones]` cover all 38 bones in the cache from one script the
     * way the reference's does — an obj category is the only grouping an
     * OldSchool cache states, and restating it as a list in content would be a
     * second copy of it kept by hand.
     *
     * `last_item` / `last_slot` / `last_verb` are set before the dispatch
     * because a bound script reads them to learn *which* item was clicked: the
     * script is addressed by obj or category, so nothing else carries the slot.
     */
    player->last_item = obj_id;
    player->last_slot = slot;
    player->last_com = component;
    player->last_verb = op_num;
    /*
     * And that is the whole of it. `TORIRSSERVER_FALLBACK_OPHELD` was here until
     * 2026-08-02 — a verb ladder matching the cache strings "Wear", "Wield" and
     * "Drop" and then `equip_from_slot` — and it is `[opheld2,_] ~equip(last_slot)`
     * and `[opheld5,_] ~dropslot(last_slot)` now, the reference's own two lines,
     * in `player/scripts/equip.rs2` and `player/scripts/drop.rs2`.
     *
     * A miss answers the way `[opobj<n>]`'s does and for the same reason: the
     * reference's engine says `Player.defaultOp` and nothing else. That is a
     * behaviour change for the ops the ladder used to sweep up — it acted on a
     * *verb string* wherever the cache put it, and it equipped anything wearable
     * on any op index that carried no verb at all. Both of those are addressed
     * by content now, and an op nothing binds says so.
     *
     * FAILED is deliberately silent: a script that aborted has already reported
     * itself, and speaking over it re-creates exactly the indistinguishability
     * the inverted fallback exists to remove (§3.18).
     */
    if( op_num >= 1 && op_num <= 5 &&
        ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_OPHELD1 + (op_num - 1), obj_id,
                                    info->category > 0 ? info->category : -1,
                                    -1) == TORIRSSERVER_TRIGGER_NONE )
        ToriRSServer_Say(srv, "nothing_interesting_message", NULL);
}

/*
 * Portal Nexus configuration is deliberately client-staged.  Interface 19's
 * original CS2 mutates the *_temp varbits while an entry is dragged, then the
 * server validates and commits that staging area when Confirm is clicked.
 * IF_BUTTOND carries enough information to mirror those mutations: the source
 * and destination dynamic-child ids are the destination-list ordinal and slot.
 *
 * https://oldschool.runescape.wiki/w/Portal_nexus#Customisation_and_usage
 */
static int
ToriRSServer_TeleNexusSlotVarbit(int slot, int temporary)
{
    char name[64];

    if( slot < 1 || slot > 45 )
        return -1;
    snprintf(name, sizeof(name), "poh_nexus_tele_%d%s", slot,
             temporary ? "_temp" : "");
    return ToriRSServer_ContentVarSymbol(TORIRSSERVER_PACK_VARBIT, name);
}

static int
ToriRSServer_TeleNexusSlotGet(struct ToriRSServerPlayer* player, int slot, int temporary)
{
    int varbit = ToriRSServer_TeleNexusSlotVarbit(slot, temporary);

    return varbit >= 0 ? ToriRSServer_VarbitGet(player, varbit) : 0;
}

static void
ToriRSServer_TeleNexusSlotSet(
    struct ToriRSServer* srv,
    int slot,
    int temporary,
    int value)
{
    int varbit = ToriRSServer_TeleNexusSlotVarbit(slot, temporary);

    if( varbit >= 0 )
        ToriRSServer_VarbitSet(srv, varbit, value);
}

static int
ToriRSServer_TeleNexusCapacity(struct ToriRSServerPlayer* player)
{
    int id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT, "varbit_poh_nexus_id");
    int tier = id >= 0 ? ToriRSServer_VarbitGet(player, id) : 0;

    if( tier == 1 )
        return 4;
    if( tier == 2 )
        return 8;
    if( tier == 3 )
        return 41;
    return 0;
}

static int
ToriRSServer_TeleNexusStageDrag(
    struct ToriRSServer* srv,
    int src_com,
    int src_slot,
    int dst_com,
    int dst_slot)
{
    /* enum_1375's exact 41-entry ordering in the rev-239 cache. */
    static const int destination_by_row[41] = {
        1,  2,  3,  4,  11, 5,  31, 6,  8,  7,  9,  18, 14, 17,
        10, 12, 13, 16, 15, 19, 20, 21, 22, 23, 24, 25, 26, 27,
        28, 29, 30, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41,
    };
    struct ToriRSServerPlayer* player = srv->active_player;
    int available = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_COMPONENT, "telenexus:non_slotted_list");
    int slotted = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_COMPONENT, "telenexus:slotted_list");
    int left_click = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_COMPONENT, "telenexus:click_layer");
    /* The slots' scroll layer: the client's own drop script accepts a row
     * dropped anywhere on it (torirs_poh_nexus_drop's target 19:42), and that
     * is the component the client names as the drop's destination. */
    int slots_area = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_COMPONENT, "telenexus:scrolling2");
    int capacity = ToriRSServer_TeleNexusCapacity(player);

    if( capacity == 0 || available < 0 || slotted < 0 || left_click < 0 )
        return 0;

    if( src_com == available && (dst_com == slotted || (slots_area >= 0 && dst_com == slots_area)) )
    {
        int destination;

        if( src_slot < 1 || src_slot > 41 )
            return 1;
        destination = destination_by_row[src_slot - 1];
        for( int slot = 1; slot <= capacity; slot++ )
            if( ToriRSServer_TeleNexusSlotGet(player, slot, 1) == destination )
                return 1;
        for( int slot = 1; slot <= capacity; slot++ )
        {
            if( ToriRSServer_TeleNexusSlotGet(player, slot, 1) == 0 )
            {
                ToriRSServer_TeleNexusSlotSet(srv, slot, 1, destination);
                break;
            }
        }
        return 1;
    }

    if( src_com != slotted || src_slot < 1 || src_slot > capacity )
        return 0;
    if( dst_com == slotted )
    {
        int source;
        int target;

        if( dst_slot < 1 || dst_slot > capacity || dst_slot == src_slot )
            return 1;
        source = ToriRSServer_TeleNexusSlotGet(player, src_slot, 1);
        target = ToriRSServer_TeleNexusSlotGet(player, dst_slot, 1);
        ToriRSServer_TeleNexusSlotSet(srv, src_slot, 1, target);
        ToriRSServer_TeleNexusSlotSet(srv, dst_slot, 1, source);
        return 1;
    }
    if( dst_com == available )
    {
        ToriRSServer_TeleNexusSlotSet(srv, src_slot, 1, 0);
        return 1;
    }
    if( dst_com == left_click )
    {
        int varbit = ToriRSServer_ContentSymbol(
            TORIRSSERVER_PACK_VARBIT, "varbit_poh_nexus_left_click_temp");
        int destination = ToriRSServer_TeleNexusSlotGet(player, src_slot, 1);

        if( varbit >= 0 && destination > 0 )
            ToriRSServer_VarbitSet(srv, varbit, destination);
        return 1;
    }
    return 0;
}

static void
ToriRSServer_TeleNexusStageClick(
    struct ToriRSServer* srv,
    int component,
    int sub,
    int op_num)
{
    int clear = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_COMPONENT, "telenexus:click_text");
    int options = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_COMPONENT, "telenexus:radio_button_options");
    int mode_options = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_COMPONENT, "telenexus_teleport:options_layer");
    int varbit = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_VARBIT, "varbit_poh_nexus_left_click_temp");
    int value;

    if( op_num != 1 )
        return;
    if( component == mode_options && (sub == 2 || sub == 3) )
    {
        int mode = ToriRSServer_ContentSymbol(
            TORIRSSERVER_PACK_VARBIT, "varbit_poh_nexus_tele_scry_mode");

        if( mode >= 0 )
            ToriRSServer_VarbitSet(srv, mode, sub == 3);
        return;
    }
    if( varbit < 0 )
        return;
    if( component == clear )
    {
        ToriRSServer_VarbitSet(srv, varbit, 0);
        return;
    }
    if( component != options )
        return;

    value = ToriRSServer_VarbitGet(srv->active_player, varbit);
    /* The alternate teleport paired by param_679 is encoded as base + 150,
     * exactly as clientscript telenexus_radio_click does it. */
    if( sub == 2 && value > 150 )
        ToriRSServer_VarbitSet(srv, varbit, value - 150);
    else if( sub == 3 && value > 0 && value < 150 )
        ToriRSServer_VarbitSet(srv, varbit, value + 150);
}

/* INV_BUTTOND / IfButtonD: rev-230 dual-endpoint frame (16 bytes):
 *   srcCom p4 LE, srcObj p2 LE, srcSlot p2 LE+128,
 *   dstCom p4 BE, dstObj p2 BE+128, dstSlot p2 BE+128.
 * The endpoint object fields are the item ids painted on the two widgets
 * AFTER the CS2 drag hook has optimistically repainted them (swapped), and
 * rev239 paints a client-only null object (6512) on empty cells. They say
 * nothing reliable about the container, so the backpack path ignores them.
 * The hook does not mutate the logical inventory; this packet is what
 * actually moves the items, and the following transmit reconciles that paint
 * with server state.
 *
 * Same-component moves inside the backpack and bankmain items are accepted.
 * Bank item → bankmain:tabs assigns the stack to that tab (updates tab_size).
 * Other cross-container drags are refused — the mock has no equip-by-drag. */
static void
handle_inv_buttond(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct RsprotBuf buf;
    int src_com;
    int src_obj;
    int src_slot;
    int dst_com;
    int dst_obj;
    int dst_slot;
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 20);
    src_com = rsprot_g4_4321(&buf);
    src_obj = rsprot_g4_1234(&buf);
    src_slot = rsprot_g2_21_add128(&buf);
    dst_com = rsprot_g4_1234(&buf);
    dst_obj = rsprot_g4_1234(&buf);
    dst_slot = rsprot_g2_12_add128(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;

    /* "No item" is -1 here: each revision's translate reads its own sentinel
     * as that (wire_in_inv_buttond). */

    if( srv->verbose )
        fprintf(
            stderr,
            "torirsserver: <- INV_BUTTOND %d|%d#%d (obj %d) -> %d|%d#%d (obj %d)\n",
            (src_com >> 16) & 0xffff,
            src_com & 0xffff,
            src_slot,
            src_obj,
            (dst_com >> 16) & 0xffff,
            dst_com & 0xffff,
            dst_slot,
            dst_obj);

    if( ToriRSServer_TeleNexusStageDrag(
            srv, src_com, src_slot, dst_com, dst_slot) )
        return;

    if( src_com == ids->com_inventory_items || src_com == ids->com_bankside_items ||
        src_com == ids->com_equipment_side_items )
    {
        struct ToriRSServerItem swap;

        /* The normal gameframe and the bank and equipment-stats side panels are
         * named views of the backpack. A drag remains within the surface it started on; the
         * component selects the view while the slots index the same container. */
        if( src_com != dst_com )
            return;
        if( src_slot == dst_slot )
            return;
        if( src_slot < 0 || src_slot >= TORIRSSERVER_INV_SLOTS || dst_slot < 0 ||
            dst_slot >= TORIRSSERVER_INV_SLOTS )
            return;
        /* The slots are the move; the two obj fields are not checked. The
         * rev-239 client runs the cell's onDragComplete script (class415
         * method3748) before class108.method3759 writes this packet, and the
         * inventory's script repaints the two cells first: the source field
         * carries the destination's old item, or the null placeholder 6512
         * when the destination was empty. Comparing them to player->inv
         * refused every vanilla-client drag. RSMod's HeldOpScript.dragHeld
         * moves by slot alone for the same reason. */
        swap = player->inv[src_slot];
        inv_set(player, src_slot, player->inv[dst_slot].obj_id, player->inv[dst_slot].count);
        inv_set(player, dst_slot, swap.obj_id, swap.count);
        return;
    }

    if( src_com == ids->com_bankmain_items )
    {
        struct ToriRSServerBank* bank = &player->bank;

        if( src_slot < 0 || src_slot >= bank->size )
            return;
        if( src_obj >= 0 && bank->slots[src_slot].obj_id != src_obj )
            return;

        /* Drop onto the tab strip: child 0..9 backgrounds, 10..19 icons
         * (script_505). Kronos maps the same way (toSlot - 10). */
        if( dst_com == ids->com_bankmain_tabs )
        {
            int dest_tab = dst_slot;

            if( dest_tab >= 10 && dest_tab <= 19 )
                dest_tab -= 10;
            else if( dest_tab < 0 || dest_tab > 9 )
                return;
            ToriRSServer_BankMoveToTab(srv, src_slot, dest_tab);
            return;
        }

        if( src_com != dst_com )
            return;
        if( dst_slot < 0 || dst_slot >= bank->size )
            return;
        if( src_slot == dst_slot )
            return;
        if( dst_obj >= 0 && bank->slots[dst_slot].obj_id != dst_obj )
            return;
        if( dst_obj < 0 && bank->slots[dst_slot].obj_id >= 0 )
            return;

        ToriRSServer_BankMoveSlot(srv, src_slot, dst_slot);
        return;
    }
}

/*
 * What an npc op does when no content claimed it.
 *
 * "Attack" is engine behaviour, not content. The verb comes from the npc's own
 * cache record — the same five ops the client built its right-click menu from —
 * so anything OldSchool made attackable is attackable here, with no per-npc
 * script line and no separate list to keep in step with the client's. Which op
 * index carries it varies (a goblin's Attack is op 2, a guard's is op 1), which
 * is exactly why the index is not hardcoded.
 */
static void
interaction_engine_npc(
    struct ToriRSServer* srv,
    int slot,
    int op_num)
{
    struct ToriRSServerNpc* npc;
    const struct ToriRSServerNpcInfo* info;
    const char* verb;

    if( slot < 0 || slot >= TORIRSSERVER_NPC_MAX || !srv->npcs[slot].active )
        return;
    npc = &srv->npcs[slot];

    info = ToriRSServer_NpcInfo(npc->type);
    verb = (op_num >= 1 && op_num <= 5) ? info->ops[op_num - 1] : NULL;
    if( verb && strcmp(verb, TORIRSSERVER_VERB_ATTACK) == 0 )
    {
        ToriRSServer_CombatEngage(srv, slot);
        return;
    }

    /*
     * Everything else is a greeting, and the words are content's:
     * `[proc,npc_default_chat]` (player/messages.rs2), run with this npc active
     * so it can use `npc_say` (overhead SAY on NPC_INFO).
     */
    /* The clicker, by pid: `active_player` is whoever's packet is being
     * dispatched, which for an op handler is exactly the right answer. Two
     * clients greeting the same npc each see it turn to the one who clicked. */
    if( srv->active_player )
        ToriRSServer_NpcFacePlayer(npc, srv->active_player->pid);
    ToriRSServer_ScriptsRunProcOnNpc(srv, "[proc,npc_default_chat]", slot);
}

/*
 * OPNPC<n>: p2 npc slot.
 *
 * Latches the interaction and starts the walk; the acting happens in the next
 * tick's `phase_player` (already in range) or on whichever tick the player
 * arrives -- never in this handler (see the end of it).
 */
static void
handle_opnpc(
    struct ToriRSServer* srv,
    int op_num,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int slot;
    struct ToriRSServerNpc* npc;
    const struct ToriRSServerNpcInfo* info;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    /*
     * The client names the npc by what WE called it (ToriRSServerPlayerSlotMap), so
     * this is a translation and not a cast. Using the wire value as a pool
     * index is how every npc became unclickable: the name resolved to a
     * different npc, the walk went to that one's tile, and the player was told
     * "I can't reach that" while standing on top of the one they clicked.
     */
    slot = ToriRSServer_SlotMapWorld(srv->active_player, rsprot_g2_12(&buf));
    if( !rsprot_buf_ok(&buf) || slot < 0 || slot >= TORIRSSERVER_NPC_MAX )
        return;
    npc = &srv->npcs[slot];
    if( !npc->active )
        return;
    /* An op the npc is not showing cannot be clicked: the client builds its
     * menu from the enabled ops (`npc_setops`, the `[enabled_ops]` block), so a
     * packet naming a hidden one is a client the game would not have produced.
     * The Colosseum's killed bee swarm lies hidden for 50 ticks with no ops
     * (RSProx `enabled_ops opflags=0b00000`) and must not be killed again. */
    if( op_num >= 1 && op_num <= 5 && (npc->ops_hidden & (1 << (op_num - 1))) )
        return;

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPNPC%d slot=%d type=%d\n", op_num, slot, npc->type);

    /*
     * Single-way combat is deliberately NOT asked here.
     *
     * It used to be, on this packet, and the refusal returned — so a player
     * already in a fight who clicked a second monster neither turned nor moved,
     * and the message appeared with nothing to attach it to. The reference
     * refuses the *attack*, not the click: the interaction latches, the player
     * faces the monster and walks to it, and content's
     * `[proc,player_in_combat_check]` says the line from the trigger where the
     * fight would have started (`[apnpc2,_]` every tick of a melee walk and
     * `[opnpc2,_]` on arrival; the weapon's own reach for a bow or a cast).
     *
     * The consequence is the reference's too, and it is the one players feel:
     * the click DOES abandon the fight already running, because
     * `ToriRSServer_WorldClearPendingAction` below is what every other click
     * does. Misclicking onto a second monster in singles stops you attacking
     * the first one and walks you over to be told why you cannot attack the
     * second.
     */

    /* A new interaction ends the old one — including the facing, and including
     * a dialogue still on screen from the last one. Combat is re-established by
     * the engine handler if this op is "Attack".
     *
     * Clicking the *same* npc again is the case that makes this necessary
     * rather than tidy: the [opnpc] about to run wants to park a fresh script,
     * and it cannot while the previous conversation still holds the slot. */
    ToriRSServer_WorldClearPendingAction(srv);

    info = ToriRSServer_NpcInfo(npc->type);
    /* An Attack from a ship's deck is content's to turn into a cannon order:
     * the Attack's ap label asks ~sailing_attack_target on the first tick,
     * before the rider steps. */
    ToriRSServer_WorldInteractionSet(srv, TORIRSSERVER_INTERACT_NPC, op_num, slot, npc->type, npc->x,
                                  npc->z, npc->level, info->size, info->size);
    {
        struct CollisionApproach approach;
        ToriRSServer_SceneNpcApproach(info->size, &approach);
        ToriRSServer_WorldWalkToApproach(srv, npc->x, npc->z, &approach);
    }

    /* Idle roaming resumes only after the response has had time to show. */
    npc->next_roam_tick = srv->tick + 8;

    /*
     * LATCH ONLY: the click is resolved by the next tick's `phase_player`, never
     * here. This packet is handled BETWEEN ticks, while `srv->tick` is still the
     * tick that has just finished, and it belongs to the next one: its answers
     * are held and released with that tick (torirs_server_session.h `holding`),
     * and the reference decodes it in processClientsIn and resolves it in
     * processPlayers of the same tick. Resolving it here ran the op one tick
     * early on every clock: a swing armed `%action_delay = map_clock + rate`
     * from the finished tick, so the swing after it came `rate - 1` ticks later,
     * and its `npc_queue` hit landed a tick early. That is the blowpipe's short
     * cooldown on the first shot at the next npc after a kill (2026-10-19): the
     * only time the swing loop is not already running when the click arrives.
     * `phase_player` tries the interaction before it moves, so a target already
     * in reach is acted on at the first chance the reference would give it.
     * handle_opobj, handle_oploc and handle_opheldu latch the same way.
     */
}

/*
 * The player's plane changed — drop entity/zone tracking for the old plane.
 *
 * Split out of `climb` (below) 2026-08-02 so that `p_teleport` can call it too.
 * That is not tidying: `SS_OP_P_TELEPORT` moved x/z/level and set `place_dirty`
 * and nothing else, so a script that teleported a player up a floor left the
 * client holding a level's worth of npcs, players and zone state that it had no
 * way to learn about. `maybe_rebuild` does not cover it — it fires on the scene
 * *window* moving, and a ladder does not move the window at all.
 *
 * Do **not** set `rebuild_pending`. The wire's LOC_ADD_CHANGE has no plane —
 * the client applies it to `minusedlevel` (the player's current plane) — so
 * content that must edit another plane (Kronos Inferno: tele to z1, spawn
 * flanks, tele back) relies on those locs surviving the return trip. A
 * REBUILD_* reloads scenery from the cache and would wipe them; LostCity's
 * `PathingEntity.teleport` only sets jump/INSTANT on a plane change for the
 * same reason. Entity lists and zone catch-up still reset so the new plane's
 * NPCs and ZoneMap state are re-sent without touching other levels' scenery.
 *
 * Not the caller's steps or destination: `ToriRSServer_WorldProcessInteraction`
 * has already cleared both before any `[oploc]` script runs, and a teleport that
 * is not a plane change has no business dropping a queued walk.
 */
void
ToriRSServer_WorldPlayerMoved(struct ToriRSServer* srv)
{
    assert(srv);
    /*
     * The window follows the move NOW, not at the end of the tick.
     *
     * `p_telejump` into a map-instance copy used to leave the player's window
     * on the square they left until the tick's own `maybe_rebuild`, which runs
     * after the scripts. Everything the same script did next in the copy then
     * went to a window that did not hold it: `loc_find` found none of the
     * copy's map locs, so a `loc_del` there sent nothing (Plague City's grill
     * scene), and a `loc_add` was kept but reached the client a tick after the
     * rebuild (Goblin Diplomacy's door and cave `_noop` locs, F+2 where RSProx
     * index 4367 [459] sends them with the move). Jagex's copy is the player's
     * map from the move's own tick. A move that stays inside the margins
     * rebuilds nothing (maybe_rebuild's skip test), so a short `p_teleport` is
     * unchanged.
     */
    maybe_rebuild(srv);
}

void
ToriRSServer_WorldPlayerLevelChanged(struct ToriRSServerPlayer* player)
{
    player->place_dirty = 1;
    memset(player->npc_tracked, 0, sizeof(player->npc_tracked));
    player->tracked_count = 0;
    memset(player->deck_tracked_count, 0, sizeof(player->deck_tracked_count));
    /* The zones on the new level are different zones — a zone key carries the
     * level — so this is not only "forget what you were told", it is what makes
     * the next flush compute a new active window. */
    ToriRSServer_ZonePlayerReset(player);
    /*
     * The other players are forgotten; the client's OWN entry is not. It is
     * what the login rebuild's GPI init seeded, and it is how
     * send_rebuild_normal_at tells the login rebuild from a later one: with it
     * gone, a level change that also rebuilds the scene (Captain Barnaby's
     * ferry lands on a deck at level 1) sent the login init again mid-session.
     * Our client re-seeded and carried on; the official client reads that block
     * only at login, misread the rest, and lost its own player -- a black
     * screen for good after every such trip (RuneLite, 2026-11-17).
     */
    {
        int self = ToriRSServer_PidSetHas(&player->player_tracked, player->pid);

        ToriRSServer_PidSetClear(&player->player_tracked);
        if( self )
            ToriRSServer_PidSetAdd(&player->player_tracked, player->pid);
    }
    player->tracked_player_count = 0;
}

/*
 * `climb` was here — "move the player a level, which is all a staircase or a
 * ladder does". It is `[proc,climb]` in
 * `ladders_stairs/scripts/ladders.rs2` now, four lines of `p_teleport
 * (movecoord(coord, 0, $delta, 0))` behind a plane-range guard, which is where
 * LostCity puts it (`content/scripts/ladders+stairs/`, 607 lines, none of it in
 * that tree's engine). What stayed here is the half that is owed to every
 * teleport across a plane and not only to a ladder:
 * `ToriRSServer_WorldPlayerLevelChanged` above, called from `SS_OP_P_TELEPORT`.
 *
 * OPOBJ<n>: p2 x, p2 z, p2 objId — picking something up off the floor.
 *
 * The walk and the take are one action here rather than a queued interaction:
 * the mock has no interaction model, so the player arrives instantly in game
 * terms and the client sees the walk happen underneath. Getting that wrong in
 * the other direction (take first, walk after) would let a player vacuum up
 * Lumbridge from the castle roof.
 * OPOBJ<n>: p2 x, p2 z, p2 objId — the click on a pile on the floor.
 *
 * This handler latches an interaction and walks; the act happens on arrival, in
 * `ToriRSServer_WorldProcessInteraction`. Getting that wrong in the other
 * direction (take first, walk after) would let a player vacuum up Lumbridge
 * from the castle roof.
 *
 * There is no engine behaviour behind it any more. `interaction_engine_obj`
 * lived here and was ~39 lines that took the pile whatever op number arrived,
 * because it never read one; `player/scripts/pickup.rs2` binds `[opobj3,_]`
 * instead, which is the op the client synthesises Take on and the op the
 * reference binds (43 `[opobj3,*]` scripts in LostCity's content, plus
 * `[opobj1,yommiseeds]` and `[opobj4,_category_22]` — Light on a pile of logs —
 * which are exactly the ops the deleted C answered by picking the logs up).
 */
static void
handle_opobj(
    struct ToriRSServer* srv,
    int op_num,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int tile_x;
    int tile_z;
    int obj_id;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 8);
    tile_x = rsprot_g2_12(&buf);
    tile_z = rsprot_g2_12(&buf);
    obj_id = rsprot_g4_1234(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;

    ToriRSServer_WorldClearPendingAction(srv);
    ToriRSServer_WorldInteractionSet(srv, TORIRSSERVER_INTERACT_OBJ, op_num, -1, obj_id, tile_x,
                                  tile_z, srv->active_player->level, 1, 1);
    /* Onto the tile, not beside it: a pile is picked up from on top. Exact
     * arrival first; the reach test retries 1x1 adjacent if needed. */
    {
        struct CollisionApproach exact;
        ToriRSServer_SceneObjApproach(0, &exact);
        ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &exact);
        if( !player_has_waypoints(srv->active_player) &&
            !ToriRSServer_SceneReached(srv->active_player->level, srv->active_player->x,
                                   srv->active_player->z, tile_x, tile_z, &exact) )
        {
            struct CollisionApproach adj;
            ToriRSServer_SceneObjApproach(1, &adj);
            ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &adj);
        }
    }

    /* Latch only; the next tick's phase_player resolves it (see handle_opnpc). */
}

/*
 * `interaction_engine_loc` was here — 84 lines, deleted 2026-08-02 with the
 * `TORIRSSERVER_FALLBACK_OPLOC` row it was the whole of. It did two things and both
 * are content now, which is where LostCity has always had them:
 *
 * - **the door swap.** `doors/scripts/doors.rs2` — `[oploc1,_door_closed]`,
 *   `[oploc1,_door_opened]`, `[oploc2,_door_opened]`, keyed on the category and
 *   reading the pairing out of `loc_param(next_loc_stage)`, the reference's own
 *   file verbatim. The reference's door SWINGS (`loc_del` then `loc_add` on the
 *   adjacent tile, angle turned a quarter) where this C swapped in place.
 * - **the verb ladder.** A `strcmp` against the loc's cache menu verb: "Bank"
 *   and "Use-quickly" opened the bank, "Climb-up"/"Climb-down"/"Climb" moved
 *   the player a plane. Content cannot read a menu verb, so each verb became
 *   the list of records carrying it, derived from the cache and checked against
 *   it on every `test-port`: `tools/bank_import.py` -> 78 name bindings in
 *   `interface_bank/scripts/bank_booths.rs2`, `tools/ladder_import.py` -> four
 *   allocated categories over 1,428 records plus 17 names.
 *   "Use-quickly" matched **zero** records in this cache and moved nowhere.
 *
 * Two things went with it deliberately rather than being reproduced.
 *
 * **The op number.** This function never read one — it swapped a door for any
 * op the client could send — so it also answered `Pick-lock` on a locked house
 * door, `Repair` on a damaged pest gate, `Force`, `Remove`, `Attack`, `Search`
 * and `Quick-open` by opening the thing. Measured across the whole cache that is
 * 54 (record, op) pairs, on 26 records. Content binds the op the pairing is
 * about and nothing else, so those 54 now get `Player.defaultOp` — the message —
 * which is exactly what the reference gives them, since it binds none of them
 * either. That is a wrong answer removed, not a route lost.
 *
 * **The bank booths nothing had bound.** 78 records say "Bank"; content bound
 * one. All 78 are bound now, which is what made the deletion possible and is why
 * `bank_import.py` is a generator with a `--check` rather than a hand list.
 */
/*
 * OPLOC<n>: p2 x, p2 z, p2 locId — doors, gates, stairs and ladders.
 *
 * Latches the interaction and walks to a tile beside the loc; the acting is
 * whatever content bound to [oploc<n>], and the message if nothing did.
 */
static void
handle_oploc(
    struct ToriRSServer* srv,
    int op_num,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int tile_x;
    int tile_z;
    int loc_id;
    int slot;
    struct ToriRSServerSceneLoc* loc;
    int size_x = 1;
    int size_z = 1;
    int resolved;
    const char* op;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 8);
    tile_x = rsprot_g2_12(&buf);
    tile_z = rsprot_g2_12(&buf);
    loc_id = rsprot_g4_1234(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;

    ToriRSServer_WorldClearPendingAction(srv);

    /* A deck rider stands on the native deck plane, while a clicked dock is
     * in the root ocean view. The packet has no plane field; resolve it from
     * the same view relationship that interaction reach already uses. */
    int target_level = ToriRSServer_PlayerReachLevel(srv, srv->active_player, tile_x, tile_z);

    /* The footprint decides what counts as "beside it": a two-tile gate is
     * reachable from tiles a one-tile door is not. The slot is also what the op
     * is validated against below, so it has to be found first. */
    scene_bind_covering(tile_x, tile_z);
    slot = ToriRSServer_SceneFindLoc(tile_x, tile_z, target_level, loc_id);
    loc = ToriRSServer_SceneLoc(slot);
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPLOC%d %d at %d,%d lvl=%d slot=%d\n", op_num,
                loc_id, tile_x, tile_z, target_level, slot);

    /*
     * LostCity OpLocHandler: validate ops against the multiloc-resolved child
     * before latching. Hidden / missing ops are a lagging client — drop.
     *
     * Judged against the PLACEMENT and not just the type, because
     * LOC_ADD_CHANGE_V2 lets one placement hide an op its loctype declares and
     * offer one it does not. A door that swung open and renamed its op to
     * "Close" sends a perfectly legitimate click that the type-only check
     * rejects, silently, as a lagging client.
     */
    resolved = ToriRSServer_LocResolveTransform(srv->active_player, loc_id);
    if( resolved < 0 )
        return;
    op = ToriRSServer_SceneLocPlacementOp(slot, resolved, op_num);
    if( !op || strcmp(op, "hidden") == 0 )
        return;
    if( loc )
    {
        tile_x = loc->x;
        tile_z = loc->z;
        size_x = loc->size_x > 0 ? loc->size_x : 1;
        size_z = loc->size_z > 0 ? loc->size_z : 1;
    }

    struct ToriRSServerPlayer* actor=srv->active_player;
    struct ToriRSServerVessel* helmed=player_helm_vessel(srv,actor);
    if( helmed && ToriRSServer_VesselAtTile(srv,tile_x,tile_z)==helmed )
    {
        int category=ToriRSServer_LocCategory(loc_id);
        /* A deck work order must release the physical helm before routing;
         * the reached OPLOC script cannot free a player who never gets there.
         * Mast/cloth and steering retain their combined navigation controls. */
        int remote_fathom=category==2338 && (op_num==1 || op_num==3);
        if( category!=2322 && category!=2323 && !remote_fathom )
        {
            actor->navigating_vessel=0;
            actor->navigating_vessel_serial=0;
        }
    }
    ToriRSServer_WorldInteractionSet(srv, TORIRSSERVER_INTERACT_LOC, op_num, -1, loc_id, tile_x,
                                  tile_z, target_level, size_x, size_z);
    {
        struct CollisionApproach approach;
        ToriRSServer_SceneLocApproach(slot, &approach);
        ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &approach);
    }

    /* Latch only; the next tick's phase_player resolves it (see handle_opnpc). */
}

/* ------------------------------------------------------------------ */
/* Use-on: the `*u` family                                             */
/* ------------------------------------------------------------------ */

/*
 * "Use A on B" — four packets the client has always sent and this server had no
 * route for, so they were dropped as unknown.
 *
 * The trap the whole family turns on: a use-on click carries **two** ids and
 * only one of them is the trigger's subject. The subject is the thing clicked
 * *on* — the loc, the npc, the ground obj — and the item is carried separately
 * in `last_useitem`/`last_useslot`. `Player.getOpTrigger`/`getApTrigger` read
 * `type.id` and `type.category` off `this.target`, which is the target entity;
 * the used obj appears nowhere in the lookup. Getting that backwards compiles,
 * runs, and works for any item that only ever has one target — which is why the
 * selftest uses two ids that are nowhere near each other and asserts *both*
 * directions.
 *
 * `opheldu` is the exception in every respect: both ends are items, there is
 * nothing to walk to, and its lookup is a bespoke four-rung chain that swaps the
 * two as it goes (`ToriRSServer_ScriptsRunOpheldu`).
 */

/**
 * Read the "used item" tail every `*u` packet ends with, and check it is real.
 *
 * `useObj`, `useSlot`, `useCom`. The reference resolves `useCom` to an inventory
 * through the player's own listener list and then asks that inventory whether
 * `useSlot` holds `useObj`; this server has no listener model, so the check is
 * against the backpack, which is the only container a use-on can come from here
 * and the same check `handle_opheld` already makes for its own slot.
 *
 * Returns 0 when the click describes something the player is not holding, which
 * is a lagged or lying client and not an error worth answering.
 */
static int
useon_tail(
    struct ToriRSServer* srv,
    struct RsprotBuf* buf,
    int component_bytes,
    int* out_obj,
    int* out_slot)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int use_obj = rsprot_g4_1234(buf);
    int use_slot = rsprot_g2_12(buf);
    int use_com = component_bytes == 4 ? rsprot_g4_1234(buf) : rsprot_g2_12(buf);

    (void)use_com;
    if( !rsprot_buf_ok(buf) )
        return 0;
    if( use_slot < 0 || use_slot >= TORIRSSERVER_INV_SLOTS )
        return 0;
    if( player->inv[use_slot].obj_id != use_obj )
        return 0;
    *out_obj = use_obj;
    *out_slot = use_slot;
    return 1;
}

/*
 * OPHELDU: obj, slot, com, useObj, useSlot, useCom — "use item A on item B".
 *
 * Answered on the spot rather than queued as an interaction, because there is
 * nothing to walk to. `OpHeldUHandler` does the same: it validates, latches, and
 * runs the script inside the handler.
 *
 * The component is 4 bytes here and 2 on the other three, which is the client's
 * own asymmetry (`net_out_opheldu` writes `out_p_com`, `net_out_oplocu` writes
 * `p2`) and is why the decode is per-packet rather than shared.
 */
static void
handle_opheldu(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct RsprotBuf buf;
    int obj_id;
    int slot;
    int component;
    int use_obj;
    int use_slot;
    const struct ToriRSServerObjInfo* info;
    const struct ToriRSServerObjInfo* use_info;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 20);
    obj_id = rsprot_g4_1234(&buf);
    slot = rsprot_g2_12(&buf);
    component = rsprot_g4_1234(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;
    if( slot < 0 || slot >= TORIRSSERVER_INV_SLOTS || player->inv[slot].obj_id != obj_id )
        return;
    if( !useon_tail(srv, &buf, 4, &use_obj, &use_slot) )
        return;

    info = ToriRSServer_ObjInfo(obj_id);
    use_info = ToriRSServer_ObjInfo(use_obj);
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPHELDU obj=%d (%s) slot=%d com=%d|%d use=%d (%s) slot=%d\n",
                obj_id, info->name, slot, (component >> 16) & 0xffff, component & 0xffff, use_obj,
                use_info->name, use_slot);

    ToriRSServer_WorldClearPendingAction(srv);

    /* Latched before the dispatch, and in this order, because the dispatch
     * *swaps* them: `last_item` is whichever of the two the bound script is
     * named after by the time it runs. */
    player->last_item = obj_id;
    player->last_slot = slot;
    player->last_com = component;
    player->last_useitem = use_obj;
    player->last_useslot = use_slot;

    if( ToriRSServer_ScriptsRunOpheldu(srv, obj_id, info->category > 0 ? info->category : -1, use_obj,
                                    use_info->category > 0 ? use_info->category : -1) ==
        TORIRSSERVER_TRIGGER_NONE )
        ToriRSServer_Say(srv, "nothing_interesting_message", NULL);
}

/**
 * The shared tail of the three use-on packets that *are* interactions.
 *
 * They differ only in what they name as a target, so the latch, the walk and the
 * "act on arrival" are one function. `use_on` is set on the interaction rather
 * than passed to `ToriRSServer_WorldInteractionSet`, so the three existing op
 * handlers' call sites stay untouched — Phase 3 has to delete fallback calls out
 * of this file and a re-flowed signature would collide with that.
 */
static void
useon_interact(
    struct ToriRSServer* srv,
    enum ToriRSServerInteractionKind kind,
    int npc_slot,
    int target_id,
    int tile_x,
    int tile_z,
    int level,
    int size_x,
    int size_z,
    int use_obj,
    int use_slot)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    ToriRSServer_WorldClearPendingAction(srv);

    player->last_useitem = use_obj;
    player->last_useslot = use_slot;

    /* op 1 is a placeholder: `interaction_ap_trigger` ignores it once `use_on`
     * is set, because a use-on has no op number — "use this on that" is the
     * whole verb. */
    ToriRSServer_WorldInteractionSet(srv, kind, 1, npc_slot, target_id, tile_x, tile_z, level, size_x,
                                  size_z);
    player->interaction.use_on = 1;

    if( kind == TORIRSSERVER_INTERACT_OBJ )
    {
        struct CollisionApproach exact;
        ToriRSServer_SceneObjApproach(0, &exact);
        ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &exact);
        if( !player_has_waypoints(player) &&
            !ToriRSServer_SceneReached(player->level, player->x, player->z, tile_x, tile_z, &exact) )
        {
            struct CollisionApproach adj;
            ToriRSServer_SceneObjApproach(1, &adj);
            ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &adj);
        }
    }
    else if( kind == TORIRSSERVER_INTERACT_NPC || kind == TORIRSSERVER_INTERACT_PLAYER )
    {
        struct CollisionApproach approach;
        ToriRSServer_SceneNpcApproach(size_x, &approach);
        ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &approach);
    }
    else
    {
        int loc_slot = find_interaction_loc(tile_x, tile_z, level, target_id);
        struct CollisionApproach approach;
        ToriRSServer_SceneLocApproach(loc_slot, &approach);
        ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &approach);
    }

    /* Latch only; the next tick's phase_player resolves it (see handle_opnpc). */
}

/*
 * The cast twin of `useon_interact`: latch the target, walk to it, and let the
 * arrival resolve to the `t` trigger family.
 *
 * Everything about the walk is identical — a cast is an interaction like any
 * other — so the only difference is which field the interaction carries.
 * `use_on` names an item and leaves the trigger keyed by the target;
 * `spell` names the spell's component and makes the SPELL the trigger's
 * subject, which is what `[apnpct,magic_spellbook:wind_strike]` matches on.
 * See ToriRSServerInteraction.spell and interaction_ap_trigger, which already knew
 * how to route this and had no caller from the wire.
 *
 * No check that the target advertises anything: an npc does not have to offer
 * an option to be castable at, and the reference tests only that the spell
 * component is non-null (the same rule `p_opnpct` follows).
 */
static void
spell_interact(
    struct ToriRSServer* srv,
    enum ToriRSServerInteractionKind kind,
    int npc_slot,
    int target_id,
    int tile_x,
    int tile_z,
    int level,
    int size_x,
    int size_z,
    int spell_component)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    if( spell_component <= 0 )
        return;

    ToriRSServer_WorldClearPendingAction(srv);

    /* op 1 is a placeholder, as in useon_interact: once `spell` is set
     * `interaction_ap_trigger` ignores the op number entirely. */
    ToriRSServer_WorldInteractionSet(srv, kind, 1, npc_slot, target_id, tile_x, tile_z, level, size_x,
                                  size_z);
    player->interaction.spell = spell_component;

    if( kind == TORIRSSERVER_INTERACT_OBJ )
    {
        struct CollisionApproach exact;
        ToriRSServer_SceneObjApproach(0, &exact);
        ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &exact);
        if( !player_has_waypoints(player) &&
            !ToriRSServer_SceneReached(player->level, player->x, player->z, tile_x, tile_z, &exact) )
        {
            struct CollisionApproach adj;
            ToriRSServer_SceneObjApproach(1, &adj);
            ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &adj);
        }
    }
    else if( kind == TORIRSSERVER_INTERACT_NPC || kind == TORIRSSERVER_INTERACT_PLAYER )
    {
        struct CollisionApproach approach;
        ToriRSServer_SceneNpcApproach(size_x, &approach);
        ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &approach);
    }
    else
    {
        int loc_slot = ToriRSServer_SceneFindLoc(tile_x, tile_z, level, target_id);
        struct CollisionApproach approach;
        ToriRSServer_SceneLocApproach(loc_slot, &approach);
        ToriRSServer_WorldWalkToApproach(srv, tile_x, tile_z, &approach);
    }

    /* Latch only; the next tick's phase_player resolves it (see handle_opnpc). */
}

/* The `p4 spellComponent` tail every targeted-cast body ends with. Four bytes,
 * unlike the use-on tail's two, because the component IS the trigger subject
 * here — see put_spell_tail in osrs239_inbound.c. */
static int
spell_tail(
    struct RsprotBuf* buf,
    int* out_spell)
{
    int spell = rsprot_g4_1234(buf);
    if( !rsprot_buf_ok(buf) || spell <= 0 )
        return 0;
    *out_spell = spell;
    return 1;
}

/* OPLOCT: p2 x, p2 z, p2 locId, p4 spellComponent. */
static void
handle_oploct(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int tile_x;
    int tile_z;
    int loc_id;
    int spell;
    int slot;
    struct ToriRSServerSceneLoc* loc;
    int size_x = 1;
    int size_z = 1;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 12);
    tile_x = rsprot_g2_12(&buf);
    tile_z = rsprot_g2_12(&buf);
    loc_id = rsprot_g4_1234(&buf);
    if( !rsprot_buf_ok(&buf) || !spell_tail(&buf, &spell) )
        return;

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPLOCT loc=%d at %d,%d spell=%d|%d\n", loc_id, tile_x, tile_z,
                (spell >> 16) & 0xffff, spell & 0xffff);

    slot = ToriRSServer_SceneFindLoc(tile_x, tile_z, srv->active_player->level, loc_id);
    loc = ToriRSServer_SceneLoc(slot);
    if( loc )
    {
        tile_x = loc->x;
        tile_z = loc->z;
        size_x = loc->size_x > 0 ? loc->size_x : 1;
        size_z = loc->size_z > 0 ? loc->size_z : 1;
    }
    spell_interact(srv, TORIRSSERVER_INTERACT_LOC, -1, loc_id, tile_x, tile_z,
                   srv->active_player->level, size_x, size_z, spell);
}

/* OPNPCT: p2 npcSlot, p4 spellComponent. */
static void
handle_opnpct(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int slot;
    int spell;
    struct ToriRSServerNpc* npc;
    const struct ToriRSServerNpcInfo* info;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 6);
    /*
     * The client names the npc by what WE called it (ToriRSServerPlayerSlotMap), so
     * this is a translation and not a cast. Using the wire value as a pool
     * index is how every npc became unclickable: the name resolved to a
     * different npc, the walk went to that one's tile, and the player was told
     * "I can't reach that" while standing on top of the one they clicked.
     */
    slot = ToriRSServer_SlotMapWorld(srv->active_player, rsprot_g2_12(&buf));
    if( !rsprot_buf_ok(&buf) || slot < 0 || slot >= TORIRSSERVER_NPC_MAX )
        return;
    if( !spell_tail(&buf, &spell) )
        return;
    npc = &srv->npcs[slot];
    if( !npc->active )
        return;

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPNPCT slot=%d type=%d spell=%d|%d\n", slot, npc->type,
                (spell >> 16) & 0xffff, spell & 0xffff);

    /*
     * Single-way applies to a spell as much as to a sword — a cast is an
     * attack, and the reference's gate is on the fight rather than on the
     * weapon. It is asked where the Attack click's is, by content's spell
     * checks (`[proc,player_in_combat_check]` from player_magic.rs2), so a
     * refused cast turns the caster toward the target and answers at spell
     * range instead of dropping the click.
     *
     * Every npc-targeted spell, not only the combat book's: this tree has no
     * flag on a spell that says which are attacks, and the ones that are not
     * (a cure, a charge) are cast on a player or a loc rather than on a
     * monster. A refusal therefore costs nothing that a player could otherwise
     * have done to a monster they are not allowed to attack.
     */

    info = ToriRSServer_NpcInfo(npc->type);
    spell_interact(srv, TORIRSSERVER_INTERACT_NPC, slot, npc->type, npc->x, npc->z, npc->level,
                   info->size, info->size, spell);

    /* Same reason as OPNPCU: idle roaming stays parked until the response has
     * had time to show, and the npc may not have survived the dispatch. */
    if( npc->active )
        npc->next_roam_tick = srv->tick + 8;
}

/* OPOBJT: p2 x, p2 z, p2 objId, p4 spellComponent. */
static void
handle_opobjt(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int tile_x;
    int tile_z;
    int obj_id;
    int spell;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 12);
    tile_x = rsprot_g2_12(&buf);
    tile_z = rsprot_g2_12(&buf);
    obj_id = rsprot_g4_1234(&buf);
    if( !rsprot_buf_ok(&buf) || !spell_tail(&buf, &spell) )
        return;

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPOBJT obj=%d at %d,%d spell=%d|%d\n", obj_id, tile_x, tile_z,
                (spell >> 16) & 0xffff, spell & 0xffff);

    spell_interact(srv, TORIRSSERVER_INTERACT_OBJ, -1, obj_id, tile_x, tile_z,
                   srv->active_player->level, 1, 1, spell);
}

/* OPPLAYERT: p2 player pid, p4 spellComponent.  Revision 239's inbound
 * adapter has decoded this shape since the targeted-cast family landed, but
 * the world route used to omit it entirely. */
static void
handle_opplayert(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int pid;
    int spell;
    int slot = -1;
    struct ToriRSServerPlayer* target;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 6);
    pid = rsprot_g2_12(&buf);
    if( !rsprot_buf_ok(&buf) || !spell_tail(&buf, &spell) )
        return;

    /* The packet names the player by the GPI index the server published in
     * PLAYER_INFO and the login response (pool pid + 1), never by the pool
     * slot: see ToriRSServer_WirePlayerIndex. Comparing against the pool pid
     * silently dropped every player-targeted click from a real client. */
    for( int i = 0; i < srv->player_count; i++ )
    {
        if( srv->players[i].active && ToriRSServer_WirePlayerIndex(srv->players[i].pid) == pid )
        {
            slot = i;
            break;
        }
    }
    if( slot < 0 || &srv->players[slot] == srv->active_player )
        return;
    target = &srv->players[slot];

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPPLAYERT pid=%d spell=%d|%d\n", pid,
                (spell >> 16) & 0xffff, spell & 0xffff);

    spell_interact(srv, TORIRSSERVER_INTERACT_PLAYER, slot, target->pid, target->x,
                   target->z, target->level, 1, 1, spell);
}

/*
 * OPHELDT: p2 obj, p2 slot, p4 itemComponent, p4 spellComponent — "cast this
 * spell on that inventory item" (High Alchemy, Superheat, the enchants).
 *
 * Answered on the spot rather than queued, exactly as OPHELDU is and for the
 * same reason: the item is already in the player's hand, so there is nothing to
 * walk to. The trigger's subject is the SPELL — `[opheldt,magic_spellbook:
 * high_alchemy]`, one script per spell — and the item travels in `last_item`,
 * which is how the content reads it (`@magic_spell_high_alch(^highlvl_alchemy,
 * last_item)`).
 */
static void
handle_opheldt(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct RsprotBuf buf;
    int obj_id;
    int slot;
    int component;
    int spell;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 14);
    obj_id = rsprot_g4_1234(&buf);
    slot = rsprot_g2_12(&buf);
    component = rsprot_g4_1234(&buf);
    if( !rsprot_buf_ok(&buf) || !spell_tail(&buf, &spell) )
        return;
    if( slot < 0 || slot >= TORIRSSERVER_INV_SLOTS || player->inv[slot].obj_id != obj_id )
        return;

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPHELDT obj=%d (%s) slot=%d com=%d|%d spell=%d|%d\n", obj_id,
                ToriRSServer_ObjInfo(obj_id)->name, slot, (component >> 16) & 0xffff,
                component & 0xffff, (spell >> 16) & 0xffff, spell & 0xffff);

    ToriRSServer_WorldClearPendingAction(srv);

    player->last_item = obj_id;
    player->last_slot = slot;
    player->last_com = component;

    if( ToriRSServer_ScriptsRunSpellTrigger(srv, SS_TRIGGER_OPHELDT, spell, -1, -1, -1) ==
        TORIRSSERVER_TRIGGER_NONE )
        ToriRSServer_Say(srv, "nothing_interesting_message", NULL);
}

/* OPLOCU: p2 x, p2 z, p2 locId, then the used-item tail. */
static void
handle_oplocu(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int tile_x;
    int tile_z;
    int loc_id;
    int use_obj;
    int use_slot;
    int slot;
    struct ToriRSServerSceneLoc* loc;
    int size_x = 1;
    int size_z = 1;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 16);
    tile_x = rsprot_g2_12(&buf);
    tile_z = rsprot_g2_12(&buf);
    loc_id = rsprot_g4_1234(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;
    if( !useon_tail(srv, &buf, 2, &use_obj, &use_slot) )
        return;

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPLOCU loc=%d at %d,%d use=%d slot=%d\n", loc_id, tile_x,
                tile_z, use_obj, use_slot);

    /* The footprint decides what counts as "beside it", exactly as OPLOC<n>. */
    scene_bind_covering(tile_x, tile_z);
    slot = ToriRSServer_SceneFindLoc(tile_x, tile_z, srv->active_player->level, loc_id);
    loc = ToriRSServer_SceneLoc(slot);
    if( loc )
    {
        tile_x = loc->x;
        tile_z = loc->z;
        size_x = loc->size_x > 0 ? loc->size_x : 1;
        size_z = loc->size_z > 0 ? loc->size_z : 1;
    }

    struct ToriRSServerPlayer* actor = srv->active_player;
    struct ToriRSServerVessel* boat = ToriRSServer_VesselAtTile(srv, actor->x, actor->z);
    if( boat && ToriRSServer_VesselAtTile(srv, tile_x, tile_z) == boat )
    {
        actor->navigating_vessel = 0;
        actor->navigating_vessel_serial = 0;
    }
    useon_interact(srv, TORIRSSERVER_INTERACT_LOC, -1, loc_id, tile_x, tile_z,
                   srv->active_player->level, size_x, size_z, use_obj, use_slot);
}

/* OPNPCU: p2 npcSlot, then the used-item tail. */
static void
handle_opnpcu(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int slot;
    int use_obj;
    int use_slot;
    struct ToriRSServerNpc* npc;
    const struct ToriRSServerNpcInfo* info;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 10);
    /*
     * The client names the npc by what WE called it (ToriRSServerPlayerSlotMap), so
     * this is a translation and not a cast. Using the wire value as a pool
     * index is how every npc became unclickable: the name resolved to a
     * different npc, the walk went to that one's tile, and the player was told
     * "I can't reach that" while standing on top of the one they clicked.
     */
    slot = ToriRSServer_SlotMapWorld(srv->active_player, rsprot_g2_12(&buf));
    if( !rsprot_buf_ok(&buf) || slot < 0 || slot >= TORIRSSERVER_NPC_MAX )
        return;
    if( !useon_tail(srv, &buf, 2, &use_obj, &use_slot) )
        return;
    npc = &srv->npcs[slot];
    if( !npc->active )
        return;

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPNPCU slot=%d type=%d use=%d slot=%d\n", slot, npc->type,
                use_obj, use_slot);

    info = ToriRSServer_NpcInfo(npc->type);
    useon_interact(srv, TORIRSSERVER_INTERACT_NPC, slot, npc->type, npc->x, npc->z, npc->level,
                   info->size, info->size, use_obj, use_slot);

    /* Idle roaming resumes only after the response has had time to show, as it
     * does for OPNPC<n>. Set after the dispatch because the script may have
     * despawned the npc. */
    if( npc->active )
        npc->next_roam_tick = srv->tick + 8;
}

/* OPOBJU: p2 x, p2 z, p2 objId, then the used-item tail. */
static void
handle_opobju(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int tile_x;
    int tile_z;
    int obj_id;
    int use_obj;
    int use_slot;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 16);
    tile_x = rsprot_g2_12(&buf);
    tile_z = rsprot_g2_12(&buf);
    obj_id = rsprot_g4_1234(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;
    if( !useon_tail(srv, &buf, 2, &use_obj, &use_slot) )
        return;

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPOBJU obj=%d at %d,%d use=%d slot=%d\n", obj_id, tile_x,
                tile_z, use_obj, use_slot);

    useon_interact(srv, TORIRSSERVER_INTERACT_OBJ, -1, obj_id, tile_x, tile_z,
                   srv->active_player->level, 1, 1, use_obj, use_slot);
}

/*
 * OPPLAYERU: p2 player index, then the used-item tail -- "use this item on that
 * player". Rev 241+ clients send it as OPPLAYERT with an inventory item
 * selected, and the inbound adapter turns that into this name
 * (wire_in_index_target), exactly as it does OPNPCT into OPNPCU. RSProx index
 * 4731 [5006] (rev 243): a Heroes' Quest key used on the partner, answered by
 * `[opplayeru,misc_key]`.
 *
 * The trigger is keyed by the ITEM, not the target: there is no player type,
 * and the reference names its `[applayeru,rotten_tomato]` after the thrown obj.
 * The player clicked is bound as the script's secondary player
 * (run_player_useon_trigger). Rev 230 had no wire opcode for this, which is
 * why it was once left out.
 */
static void
handle_opplayeru(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int pid;
    int use_obj;
    int use_slot;
    int slot = -1;
    struct ToriRSServerPlayer* target;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    CANONICAL_BODY(len, 10);
    pid = rsprot_g2_12(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;
    if( !useon_tail(srv, &buf, 2, &use_obj, &use_slot) )
        return;

    /* The GPI index, never the pool slot: see handle_opplayert. */
    for( int i = 0; i < srv->player_count; i++ )
    {
        if( srv->players[i].active && ToriRSServer_WirePlayerIndex(srv->players[i].pid) == pid )
        {
            slot = i;
            break;
        }
    }
    if( slot < 0 || &srv->players[slot] == srv->active_player )
        return;
    target = &srv->players[slot];

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPPLAYERU pid=%d use=%d slot=%d\n", pid, use_obj, use_slot);

    useon_interact(srv, TORIRSSERVER_INTERACT_PLAYER, slot, target->pid, target->x, target->z,
                   target->level, 1, 1, use_obj, use_slot);
}

/* ------------------------------------------------------------------ */
/* `::give` / `::spawn` — an id from the spelling a human has          */
/* ------------------------------------------------------------------ */

/*
 * A display name in the shape a command line can carry: lowercase, one `_` per
 * run of anything that is not a letter or a digit, no leading or trailing one.
 *
 * "Scythe of Vitur" -> `scythe_of_vitur`, "Ring of dueling(8)" ->
 * `ring_of_dueling_8`. That is deliberately the same shape the cache's own
 * gamevals use, which is what lets one spelling reach an obj through either
 * table: the pack when the cache names it, this when it does not.
 */
static void
obj_name_underscore(
    char* out,
    size_t size,
    const char* in)
{
    size_t written = 0;

    if( size == 0 )
        return;
    assert(out);
    for( ; in && *in && written + 1 < size; in++ )
    {
        unsigned char c = (unsigned char)*in;

        if( isalnum(c) )
            out[written++] = (char)tolower(c);
        else if( written > 0 && out[written - 1] != '_' )
            out[written++] = '_';
    }
    while( written > 0 && out[written - 1] == '_' )
        written--;
    out[written] = '\0';
}

/*
 * The display name a cheat argument is matched against, or NULL when the record
 * is not something a human would be naming.
 *
 * One per namespace, because the "this row is not a real record" test is not the
 * same question in both: an obj answers it through `known` plus the `null` every
 * note record carries, an npc through the name gate `ToriRSServer_NpcInfo` already
 * applies (`ToriRSServer_NpcInfoKnown`) plus the same `null`.
 */
static const char*
cheat_obj_display_name(int id)
{
    const struct ToriRSServerObjInfo* info = ToriRSServer_ObjInfo(id);

    /* Every note record is named `null` and every placeholder is unnamed;
     * neither is what a human typing an item name is asking for. */
    if( !info->known || !info->name || strcmp(info->name, "null") == 0 )
        return NULL;
    return info->name;
}

/* A record a person can actually hold: tradeable, wearable or stackable. A
 * quest prop or guide dummy that shares a real item's name is none of them. */
static int
cheat_obj_preferred(int id)
{
    const struct ToriRSServerObjInfo* info = ToriRSServer_ObjInfo(id);

    return info->tradeable || info->wearpos >= 0 || info->stackable;
}

static const char*
cheat_npc_display_name(int id)
{
    const struct ToriRSServerNpcInfo* info;

    /* The multinpc instances are nameless and `ToriRSServer_NpcInfo` would hand back
     * its "Someone" placeholder for every one of them — which would make one
     * spelling match thousands of ids. Ask the ungated question first. */
    if( !ToriRSServer_NpcInfoKnown(id) )
        return NULL;
    info = ToriRSServer_NpcInfo(id);
    if( !info->name || strcmp(info->name, "null") == 0 )
        return NULL;
    return info->name;
}

/*
 * Rung 2 of `cheat_id_from_name`: the gameval `arg` names, or -1. `wanted` is
 * `arg` already underscored (obj_name_underscore).
 *
 * The typed spelling is asked BEFORE the underscored one, because the
 * underscoring is not neutral on a gameval: it turns every run of non-alnum
 * characters into one `_` and trims the ends, and the cache's symbols carry
 * `+` (the poison tiers: `dragon_dagger_p`, `dragon_dagger_p+`,
 * `dragon_dagger_p++` are 1231, 5680 and 5698). Underscored first,
 * `::give dragon_dagger_p++` asked for `dragon_dagger_p` and got it -- a test's
 * setup silently carried the weaker item (seam15, give_takes_the_exact_symbol).
 * A spelling the underscoring leaves unchanged reaches the same id either way,
 * so the second lookup is only ever a difference for a typed display-style
 * name ("Scythe-of-Vitur") or a symbol with punctuation the pack does not
 * hold.
 */
static int
cheat_symbol_exact(
    enum ToriRSServerPackKind kind,
    const char* arg,
    const char* wanted)
{
    int match;

    assert(arg);
    assert(wanted);
    match = ToriRSServer_ContentSymbol(kind, arg);
    if( match >= 0 )
        return match;
    if( strcmp(arg, wanted) == 0 )
        return -1;
    return ToriRSServer_ContentSymbol(kind, wanted);
}

/*
 * The id a `::give`/`::spawn` argument means in one namespace, or -1.
 *
 * Four ways in, most specific first, because a cheat that guesses is worse than
 * one that refuses:
 *
 *   1. a plain number — `::give 995 1000` still has to work, and `::item` is
 *      the only other way to name an id;
 *   2. the cache's own gameval (`configs/osrs243/all.obj.compack`): first the
 *      argument exactly as typed, then underscored — `scythe_of_vitur` is
 *      22325 there either way, but `dragon_dagger_p++` (5698) is a symbol the
 *      underscoring would turn into `dragon_dagger_p` (1231), a different and
 *      weaker obj, so the typed spelling is asked first (see
 *      cheat_symbol_exact);
 *   3. the *display* name underscored, so the command still resolves against a
 *      cache whose gamevals were never packed;
 *   4. a unique substring of a gameval. Unique is the whole rule: two matches
 *      is an ambiguous request, and the caller gets the candidates to choose
 *      from rather than whichever one the scan reached first.
 *
 * `suggest` is filled only on the ambiguous and empty cases (2..N candidates,
 * or none), so a miss can say *why* it missed. NULL when the caller does not
 * want one.
 *
 * Parameterised over the namespace rather than written twice: `::spawn` asks
 * exactly this question about npcs, and the interesting part is the ladder, not
 * which table it walks. `record_count` is the exclusive bound on rung 3's scan
 * and `display_name` its accessor.
 */
static int
cheat_id_from_name(
    enum ToriRSServerPackKind kind,
    int record_count,
    const char* (*display_name)(int id),
    int (*preferred)(int id),
    const char* arg,
    char* suggest,
    size_t suggest_size)
{
    char wanted[128];
    int pack_count;
    int match = -1;
    int matches = 0;
    char* end = NULL;
    long numeric;

    assert(arg);
    if( suggest && suggest_size )
        suggest[0] = '\0';
    if( !arg[0] )
        return -1;

    numeric = strtol(arg, &end, 10);
    if( end && end != arg && *end == '\0' )
        return (int)numeric;

    obj_name_underscore(wanted, sizeof(wanted), arg);
    if( !wanted[0] )
        return -1;

    match = cheat_symbol_exact(kind, arg, wanted);
    if( match >= 0 )
        return match;

    /* Several records can share a display name, and the lowest id is not
     * always the one a person means: "Red chinchompa" is 9977 — the Hunter
     * guide's untradeable, unstackable, unwieldable prop — before the real
     * 10034. `preferred` (objs only) picks the first match that is a real
     * item; the lowest match is the answer only when none is. */
    for( int id = 0; id < record_count; id++ )
    {
        const char* name = display_name(id);
        char have[128];

        if( !name )
            continue;
        obj_name_underscore(have, sizeof(have), name);
        if( strcmp(have, wanted) != 0 )
            continue;
        /* null-sentinel: no filter */
        if( !preferred || preferred(id) )
            return id;
        if( match < 0 )
            match = id;
    }
    if( match >= 0 )
        return match;

    /* Nothing exact. Substring over the gamevals, and the answer is only an
     * answer when exactly one name carries it. */
    pack_count = ToriRSServer_ContentSymbolWalk(kind, -1, NULL, NULL);
    for( int i = 0; i < pack_count; i++ )
    {
        int id = -1;
        const char* name = NULL;

        if( !ToriRSServer_ContentSymbolWalk(kind, i, &id, &name) || !name )
            continue;
        if( !strstr(name, wanted) )
            continue;
        matches++;
        if( match < 0 )
            match = id;
        if( suggest && suggest_size && matches <= 6 )
        {
            size_t used = strlen(suggest);

            snprintf(suggest + used, suggest_size - used, "%s%s",
                     used ? ", " : "", name);
        }
    }
    /* Say how many were left out. A list that stops at six reads as the whole
     * answer, and "which of these six" is a different question from "which of
     * these two hundred" — the second means narrow the search, not choose. */
    if( matches > 6 && suggest && suggest_size )
    {
        size_t used = strlen(suggest);

        snprintf(suggest + used, suggest_size - used, " (+%d more)", matches - 6);
    }
    if( matches == 1 )
    {
        if( suggest && suggest_size )
            suggest[0] = '\0';
        return match;
    }
    return -1;
}

/** The obj a `::give` argument means, or -1. */
int
cheat_obj_from_name(
    const char* arg,
    char* suggest,
    size_t suggest_size)
{
    return cheat_id_from_name(TORIRSSERVER_PACK_OBJ, ToriRSServer_ObjInfoCount(),
                              cheat_obj_display_name, cheat_obj_preferred, arg, suggest,
                              suggest_size);
}

/** How many npcs one `::spawn` may place. A cheat's argument is typed, so it is
 *  also mistyped, and filling the npc pool looks like a world where nothing
 *  spawns rather than like a typo. */
#define TORIRSSERVER_CHEAT_SPAWN_MAX 20

/** The npc type a `::spawn` argument means, or -1. */
int
cheat_npc_from_name(
    const char* arg,
    char* suggest,
    size_t suggest_size)
{
    return cheat_id_from_name(TORIRSSERVER_PACK_NPC, ToriRSServer_NpcInfoCount(),
                              cheat_npc_display_name, NULL, arg, suggest, suggest_size);
}

/*
 * Has `::passive` been used on this npc TYPE?
 *
 * The whole of what torirs_server_combat.c asks at its two "take this player
 * as a target" decision points -- `maybe_aggress` (who STARTS a fight) and
 * the retaliation latch in `ToriRSServer_CombatHitNpc` (who fights BACK).
 * Everything else about the npc is untouched: it is still attackable, still
 * answers Talk-to and every other op, still takes damage and still dies.
 *
 * A predicate over a type number, so a negative or unknown type answers "no"
 * rather than asserting -- `npc->type` is what both callers hold and "is type
 * -1 passive" has an answer. The table is walked to `passive_npc_type_count`,
 * which is 0 in every session that never typed the cheat, so the per-tick
 * aggression sweep pays one compare for a facility it is not using.
 */
int
ToriRSServer_WorldNpcTypeIsPassive(
    const struct ToriRSServer* srv,
    int npc_type)
{
    assert(srv);
    for( int i = 0; i < srv->passive_npc_type_count; i++ )
    {
        if( srv->passive_npc_types[i] == npc_type )
            return 1;
    }
    return 0;
}

/*
 * Break off every fight the npcs of a newly-passive type are currently in,
 * and drop content's single-way stamps behind it (ToriRSServer_CombatSinglesRelease).
 *
 * Without this the cheat would only take effect on the NEXT fight: `%lastcombat`
 * is a timer that outlives the swing that stamped it
 * (TORIRSSERVER_SINGLEWAY_COMBAT_TICKS), and it is the half that refuses the
 * player his next target ("I'm already under attack."). The player's own
 * interaction goes too -- `p_opnpc(2)` is what re-arms his swing every
 * attackrate, so leaving it armed would let him keep hitting her, and every
 * hit re-stamps the `%npc_lastcombat` just dropped.
 *
 * Returns how many npcs were actually in a fight, so the cheat can say what it
 * did rather than claiming an effect it may not have had.
 */
static int
cheat_passive_break_off(
    struct ToriRSServer* srv,
    int npc_type)
{
    int broken = 0;

    assert(srv);
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];

        if( !npc->active || npc->type != npc_type )
            continue;
        if( npc->combat_target >= 0 )
            broken++;
        ToriRSServer_CombatStopNpc(srv, slot);
        ToriRSServer_CombatSinglesRelease(srv, slot);
        for( int pid = 0; pid < TORIRSSERVER_PLAYER_MAX; pid++ )
        {
            struct ToriRSServerPlayer* player = &srv->players[pid];

            if( !player->active )
                continue;
            if( player->combat_target == slot )
                ToriRSServer_CombatStopPlayerAt(player);
        }
    }
    return broken;
}

/*
 * The varp / varbit a `::setvar` argument means, or -1.
 *
 * Two rungs of `cheat_id_from_name`'s four, and that is the whole difference
 * from `::give`'s resolver: a varp has no display-name table to walk (rung 3
 * needs a `display_name(id)` accessor and a record count, which objs and npcs
 * have and vars do not), so this passes 0 and NULL and the loop over it never
 * runs. Rung 1 (a bare number), rung 2 (the cache/content gameval, which is
 * how every selftest already spells `cookquest`) and rung 4 (a unique
 * substring, with the ambiguous set reported in `suggest`) all apply
 * unchanged.
 */
int
cheat_varp_from_name(
    const char* arg,
    char* suggest,
    size_t suggest_size)
{
    return cheat_id_from_name(TORIRSSERVER_PACK_VARP, 0, NULL, NULL, arg, suggest, suggest_size);
}

/** The varbit a `::setvar` argument means, or -1. See cheat_varp_from_name. */
int
cheat_varbit_from_name(
    const char* arg,
    char* suggest,
    size_t suggest_size)
{
    return cheat_id_from_name(TORIRSSERVER_PACK_VARBIT, 0, NULL, NULL, arg, suggest, suggest_size);
}

/*
 * The id `arg` names EXACTLY in one var pack (rung 2 of `cheat_id_from_name`
 * alone), or -1. A bare number is not a name and answers -1 here, so it still
 * reaches the varp resolver's rung 1.
 *
 * `::setvar` asks this of both packs before it lets either one guess, because
 * `cheat_id_from_name` is a whole ladder per pack: asking the varp pack first
 * let its substring rung answer for a name the varbit pack holds exactly.
 * `::setvar agrith_quest` found the carrier varp `agrith_quest_varp` and
 * `::setvar cowquest` found `cowquest_main` -- each the unique varp containing
 * the typed name -- and both were then refused as carriers, while the varbits
 * actually named `agrith_quest` (1372) and `cowquest` (20106) were never asked.
 */
static int
cheat_var_exact(
    enum ToriRSServerPackKind kind,
    const char* arg)
{
    char wanted[128];
    char* end = NULL;

    assert(arg);
    (void)strtol(arg, &end, 10);
    if( end && end != arg && *end == '\0' )
        return -1;
    obj_name_underscore(wanted, sizeof(wanted), arg);
    if( !wanted[0] )
        return -1;
    return cheat_symbol_exact(kind, arg, wanted);
}

/*
 * A `::setvar` value: a decimal literal, or a `^constant` this tree declares.
 *
 * `^name` rather than a number is the point. A quest's stages are named --
 * `^cook_started`, `^cook_complete` -- and a test that writes 1 instead is
 * pinning today's numbering, which is exactly the class of literal
 * test/quests/README.md refuses everywhere else. `ToriRSServer_ContentConstant`
 * is the same table the .enum and .param loaders expand against, so a constant
 * that resolves here is the one content itself compiled with.
 *
 * `ToriRSServer_ContentConstantInt` is deliberately NOT used: it logs a
 * CONTENT_ERROR for a name it cannot find, which is right for a tree the engine
 * is loading and wrong for a word a human just typed. Returns 1 on success.
 */
static int
cheat_var_value_from_text(
    const char* text,
    int* out_value)
{
    const char* expanded = text;
    char* end = NULL;
    long value;

    assert(text);
    assert(out_value);

    if( text[0] == '^' )
    {
        expanded = ToriRSServer_ContentConstant(text);
        if( !expanded )
            return 0;
    }
    value = strtol(expanded, &end, 10);
    if( !end || end == expanded )
        return 0;
    while( *end == ' ' || *end == '\t' )
        end++;
    if( *end )
        return 0;
    *out_value = (int)value;
    return 1;
}

/*
 * The sailing boat template lives in map square m60_99 -- the off-map staging
 * region this cache authors hulls in, at tiles x 3840..3903, z 6336..6399.
 * A whole three-deck ship (`boatkit_deck_straight01`, `boatkit_shiphull_*`,
 * `boatkit_mast_*`, `boatkit_helm01`, cannons, ladders) occupies zones
 * (5..6, 5..7) on planes 0..2 -- the 16x24 tiles starting here.
 *
 * Found by decoding every `.jl2` in the content tree against the 400
 * `sailing_boat_*` loc ids: of the 696 map squares that mention sailing at
 * all, only m60_99 and m60_100 carry hulls, and only m60_99 carries an
 * assembled ship rather than a rack of bare hull models. This is why the deck
 * no longer comes from Lumbridge castle: there IS a boat-shaped map template,
 * it is simply not on the playable grid.
 */
#define VESSEL_DECK_TEMPLATE_X 3880
#define VESSEL_DECK_TEMPLATE_Z 6376

/**
 * Point every zone of a vessel's deck at the footprint starting at
 * `src_x`,`src_z` -- one source zone per deck zone, on every plane.
 *
 * Per-zone and not one repeated chunk, because a ship is not a tiling: the bow
 * sits in one source zone and the stern in another, and aiming all six deck
 * zones at the same source builds six identical midships slabs. All four
 * planes because the entity's own world is where the hull (plane 0), the main
 * deck (plane 1) and the quarterdeck (plane 2) are authored, and which of them
 * a client draws is `WevConfig.plane`'s answer, not this function's.
 */
/* A packed coord at the DECK PLANE — the plane every real hull's walkable
 * planking (and so every facility dbrow coord) is authored on. */
static int32_t
coord_pack_deck(
    int tile_x,
    int tile_z)
{
    return (int32_t)((1 << 28) | (tile_x << 14) | tile_z);
}

static void
vessel_deck_fill_from(
    struct ToriRSServerVessel* vessel,
    int src_x,
    int src_z)
{
    int zones_x = 0;
    int zones_z = 0;

    assert(vessel);
    assert(src_x >= 0);
    assert(src_z >= 0);

    ToriRSServer_VesselDeckZones(vessel, &zones_x, &zones_z);
    vessel->deck_src_x = src_x;
    vessel->deck_src_z = src_z;
    for( int level = 0; level < TORIRSSERVER_MAPINSTANCE_LEVELS; level++ )
        for( int zx = 0; zx < zones_x; zx++ )
            for( int zz = 0; zz < zones_z; zz++ )
                ToriRSServer_MapInstanceSetchunk(
                    vessel->instance,
                    level,
                    zx,
                    zz,
                    src_x + zx * 8,
                    src_z + zz * 8,
                    level,
                    0);
}


/* The engine half of furnishing a deck: the owned-boat slot, the template's
 * terrain copied into the instance, the instance built, and a newly owned
 * boat's saved-boat varbits. Fills `out` with what content's half
 * ([proc,sailing_deck_furnished]) needs -- the facilities, the owned boat's
 * saved parts -- which runs after this returns: from content, after
 * `vessel_furnish` (~sailing_furnish); from the spawn cheats, as a run of its
 * own (vessel_deck_furnished_run). It used to run those procs from in here,
 * inside the `vessel_furnish` command. */
static void
vessel_deck_build(struct ToriRSServer* srv, struct ToriRSServerVessel* vessel,
                  int src_x, int src_z, struct ToriRSServerDeckBuilt* out)
{
    int base_x = 0, base_z = 0;
    assert(srv);
    assert(vessel);
    if( vessel->config_id >= 1 && vessel->config_id <= 3 && srv->active_player )
        vessel->owner_uid = srv->active_player->pid + 1;
    /* Only the three player-owned tiers take an owned-boat slot: a temporary
     * boat (config 4) must never become one of the player's boats. */
    if( vessel->owner_uid && !vessel->cargo_slot &&
        vessel->config_id >= 1 && vessel->config_id <= 3 )
    {
        unsigned used = 0;
        for( int i=0; i<TORIRSSERVER_VESSEL_MAX; ++i )
            if( srv->vessels[i].in_use && srv->vessels[i].owner_uid==vessel->owner_uid &&
                srv->vessels[i].cargo_slot>0 && srv->vessels[i].cargo_slot<=5 )
                used |= 1u << srv->vessels[i].cargo_slot;
        for( int slot=1; slot<=5; ++slot )
            if( !(used & (1u<<slot)) ) { vessel->cargo_slot=slot; break; }
    }
    int newly_owned=0;
    if( vessel->cargo_slot>0 && srv->active_player )
    {
        char key[80];
        snprintf(key,sizeof(key),"sailing_boat_%d_owned",vessel->cargo_slot);
        int id=ToriRSServer_ContentVarSymbol(TORIRSSERVER_PACK_VARBIT,key);
        newly_owned=id>=0 && !ToriRSServer_VarbitGet(srv->active_player,id);
    }
    vessel_deck_fill_from(vessel, src_x, src_z);
    ToriRSServer_MapInstanceBuild(srv->cache, vessel->instance);
    ToriRSServer_WorldMapInstanceBuilt(srv, vessel->instance);
    ToriRSServer_MapInstanceBase(vessel->instance, &base_x, &base_z);
    if( newly_owned && vessel->cargo_slot>0 && srv->active_player )
    {
        const char* keys[] = {"owned","type","name_1","name_2","name_3","stored_hp","stored_maxhp"};
        const int values[] = {1,vessel->config_id-1,0,vessel->name_descriptor,
                              vessel->name_noun,vessel->hp,vessel->hp_max};
        for( int i=0; i<7; ++i )
        {
            char key[80];
            snprintf(key,sizeof(key),"sailing_boat_%d_%s",vessel->cargo_slot,keys[i]);
            int id=ToriRSServer_ContentVarSymbol(TORIRSSERVER_PACK_VARBIT,key);
            if( id>=0 ) ToriRSServer_VarbitSet(srv,id,values[i]);
        }
    }
    out->status = TORIRSSERVER_DECK_BUILT;
    if( newly_owned )
        out->status = TORIRSSERVER_DECK_BUILT_NEW_OWNED;
    else if( vessel->cargo_slot > 0 && srv->active_player )
        out->status = TORIRSSERVER_DECK_BUILT_OWNED;
    out->config = vessel->config_id;
    out->slot = vessel->cargo_slot;
    out->base = coord_pack_deck(base_x, base_z);
    out->src = coord_pack_deck(src_x, src_z);
}

/* Content's half of a deck a cheat built: a run of its own, not nested. */
static void
vessel_deck_furnished_run(struct ToriRSServer* srv, const struct ToriRSServerVessel* vessel,
                          const struct ToriRSServerDeckBuilt* built)
{
    int32_t args[6] = { vessel->index, built->status, built->config, built->slot,
                        built->base, built->src };
    ToriRSServer_ScriptsRunProc(srv, "[proc,sailing_deck_furnished]", args, 6);
}

int
ToriRSServer_VesselBuildPlayerDeck(struct ToriRSServer* srv, int handle,
                                   struct ToriRSServerDeckBuilt* out)
{
    assert(srv);
    assert(out);
    memset(out, 0, sizeof(*out));
    struct ToriRSServerVessel* vessel = ToriRSServer_VesselGet(srv, handle);
    /* Raft, skiff, sloop; config 4 is Will and Anne's boat in Pandemonium,
     * the cache's sailing_boat_will_anne (temporary_boat), whose deck is the
     * template zone at 3840,6400 (RSProx index 4407 [325]). */
    static const int sources[4][2] = {{3840,6456},{3840,6448},{3840,6432},{3840,6400}};
    if( !vessel || vessel->config_id < 1 || vessel->config_id > 4 )
        return 0;
    if( !ToriRSServer_VesselCanOccupy(vessel, vessel->fine_x, vessel->fine_z, vessel->angle) )
        return 0;
    int type = vessel->config_id - 1;
    vessel_deck_build(srv, vessel, sources[type][0], sources[type][1], out);
    return 1;
}

int
ToriRSServer_VesselFurnish(struct ToriRSServer* srv, int handle)
{
    struct ToriRSServerDeckBuilt built;

    assert(srv);
    if( !ToriRSServer_VesselBuildPlayerDeck(srv, handle, &built) )
        return 0;
    vessel_deck_furnished_run(srv, ToriRSServer_VesselGet(srv, handle), &built);
    return 1;
}

/* A shipwright retrieves an unoccupied owned hull to the nearest clear ocean
 * footprint. This scans actual boat geometry; it never alters collision. */
int
ToriRSServer_VesselRecover(struct ToriRSServer* srv, int handle,
                           int level, int near_x, int near_z)
{
    assert(srv);
    struct ToriRSServerVessel* vessel=ToriRSServer_VesselGet(srv,handle);
    if( !vessel || !srv->active_player || level!=0 ||
        vessel->owner_uid!=srv->active_player->pid+1 ) return 0;
    for( int i=0; i<srv->player_count; ++i )
    {
        struct ToriRSServerPlayer* rider=&srv->players[i];
        if( rider->active && ToriRSServer_VesselAtTile(srv,rider->x,rider->z)==vessel ) return 0;
    }
    for( int radius=0; radius<=24; ++radius )
        for( int dz=-radius; dz<=radius; ++dz )
            for( int dx=-radius; dx<=radius; ++dx )
            {
                if( radius && abs(dx)!=radius && abs(dz)!=radius ) continue;
                int x=(near_x+dx)*128+64, z=(near_z+dz)*128+64;
                if( !ToriRSServer_VesselCanOccupy(vessel,x,z,0) ) continue;
                /* A barely fitting berth can trap a retrieved boat beside a
                 * pier on its very first turn. Check every native heading
                 * against the real boat map before selecting this berth. */
                int turn_clear = 1;
                for( int heading = 1; heading < 16; ++heading )
                    if( !ToriRSServer_VesselCanOccupy(vessel, x, z, heading * 128) )
                    { turn_clear = 0; break; }
                if( !turn_clear ) continue;
                ToriRSServer_VesselStop(vessel);
                vessel->teleport_stamp++;
                vessel->fine_x=x; vessel->fine_z=z; vessel->level=level;
                vessel->angle=0; vessel->heading=0;
                vessel->residual_x=vessel->residual_z=0;
                vessel->sails_set=vessel->reversing=0;
                vessel->hp=vessel->hp_max;
                return 1;
            }
    return 0;
}

/* The Shipyard's dry berth: an unoccupied owned hull stood exactly there, at
 * that angle, stopped. No ocean test (see vessel_berth in gen_opcode_meta.py);
 * the same ownership and no-rider rules as a recover. */
int
ToriRSServer_VesselBerth(struct ToriRSServer* srv, int handle,
                         int level, int tile_x, int tile_z, int angle)
{
    struct ToriRSServerVessel* vessel;

    assert(srv);
    vessel = ToriRSServer_VesselGet(srv, handle);
    if( !vessel || !srv->active_player || level != 0 ||
        vessel->owner_uid != srv->active_player->pid + 1 )
        return 0;
    for( int i = 0; i < srv->player_count; ++i )
    {
        struct ToriRSServerPlayer* rider = &srv->players[i];
        if( rider->active && ToriRSServer_VesselAtTile(srv, rider->x, rider->z) == vessel )
            return 0;
    }
    ToriRSServer_VesselStop(vessel);
    vessel->teleport_stamp++;
    vessel->fine_x = tile_x * 128 + 64;
    vessel->fine_z = tile_z * 128 + 64;
    vessel->level = level;
    vessel->angle = angle & 0x7ff;
    vessel->heading = (vessel->angle / 128) & 15;
    vessel->residual_x = vessel->residual_z = 0;
    vessel->sails_set = vessel->reversing = 0;
    return 1;
}

/*
 * Server commands, so a session can be steered without a UI.
 *
 * `::~name` is the cache-independent spelling. The pristine revision-239
 * client strips the leading `::`, offers `~name` to its local typed-emote
 * parser (which cannot mistake it for `cry`, `run`, etc.), then sends `~name`
 * through CLIENT_CHEAT. Strip that marker once here, before both the content
 * debugproc namespace and the C diagnostic ladder. Plain `::name` remains an
 * alias for clients whose cache has exact local-command matching.
 *
 * Full reason this boundary exists: docs/CRYSTAL_SET_COMMAND.md.
 */
/*
 * quest-driver: t.cheat, in-process. Owner: core-scheduler
 * (docs/ARCHITECT.md).
 *
 * handle_cheat below already computes exactly this at :7784 and only ever
 * reports it to stderr before throwing it away. A quest test has no packet to
 * send and no socket to answer on -- it already holds `srv` -- so this is the
 * same call, kept.
 */
int
ToriRSServer_RunDebugprocForTest(
    struct ToriRSServer* srv,
    const char* line)
{
    assert(srv);
    assert(line);
    return ToriRSServer_ScriptsRunDebugproc(srv, line);
}

/*
 * What the reference's own `::tele` does before it moves anybody
 * (LostCity_Server engine/src/network/game/client/handler/
 * ClientCheatHandler.ts:571-591): `closeModal()`, `clearInteraction()`,
 * `unsetMapFlag()`, THEN `teleJump`. `teleJump` itself (PathingEntity.ts:
 * 281-285) keeps the interaction, which is right for a content `p_telejump`
 * mid-script, and wrong for a typed teleport: the player's target is left
 * behind at the old tile and the next tick walks him back toward it.
 *
 * Measured on this tree (seam15, build/seam_state/seam15/wander/haunted_probe):
 * Ernest the Chicken's `::goto 3088 3335 0` landed on the fountain and on the
 * SAME tick a 10-tick RUN began back toward npc slot 107, the fight the player
 * had auto-retaliated into upstairs (combat_target=107, dest 3109,3353). The
 * client read 3107,3334 -- the closest tile the chase reached -- after every
 * one of three attempts, and each re-issue re-armed the same chase. The
 * ToriRSServer_WorldTeleport path kept `combat_target` and the latched
 * interaction because only `steps_clear` ran. (The HEAD green's goto-ladder
 * "attempt 1: never arrived, still at 3096,3358,0" is a different shape: that
 * ::goto lands inside the bookcase script's p_delay and its p_teleport wins.)
 *
 * `canAccess()` (the reference's "Please finish what you are doing first.")
 * is not ported here: this tree's predicate is scripts.c's static
 * `player_can_access`, and every quest test's `goto_tile` would begin
 * refusing while a content script is delayed. Measured in seam24 with the
 * refusal in place (closeModal, then refuse a `player_delayed` player):
 * Ernest the Chicken went 67/67 -> 60/67 -- thirteen goto_tile rows needed a
 * second attempt behind a lever's or a door's p_delay, and the retried
 * landing left `pickup.rubber_tube` covered (build/quest_gate/haunted,
 * against s24_haunted_head on the HEAD binary). The orphaned-page half of
 * that seam is closed without it: no trigger STARTS while the player is
 * delayed (`player_delayed`). A goto that lands inside a script's p_delay
 * still moves the player under that script.
 */
static void
cheat_teleport_stop_action(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    assert(srv);
    assert(player);
    assert(srv->active_player == player);
    /* closeModal + clearInteraction: this tree's `clearPendingAction`, where
     * the fight is the interaction's other half (`combat_target`). */
    ToriRSServer_WorldClearPendingAction(srv);
    /* unsetMapFlag: the route is dropped by the teleport's steps_clear; the
     * flag the client still draws is dropped here. */
    player->dest_x = -1;
    player->dest_z = -1;
    player->clear_map_flag = 1;
}

/*
 * `::resetcharacter [home | fixture <name>]` -- the Scripts tab's "Reset
 * character" start (raid seam25 starting_character_state; the owner,
 * 2026-10-05: "reset character - clear inventory, clear worn items, clear
 * effects"). One live character, put into a clean state WITHOUT a relog, so a
 * script's setup never runs into the last script's full backpack (seam23:
 * Verzik's setup failed after three rooms on one account).
 *
 * WHAT IT CLEARS, in this order:
 *   raids       an active Theatre / Chambers / Tombs session is left through
 *               content's own `~tob_leave` / `~cox_leave` / `~toa_leave`
 *               (they free the instance and teleport outside -- the one case
 *               in which a plain reset moves the character).
 *   action      the pending interaction, combat target and route
 *               (cheat_teleport_stop_action).
 *   backpack    every slot emptied (ContainerClearSlot, as `::clearinv`).
 *   worn        every slot emptied -- REMOVED, not dropped and not moved to
 *               the backpack -- then the recompute death.rs2 runs after it
 *               takes a player's gear: `~update_bas`,
 *               `~combat_weapon_category_sync`, `~equipment_refresh`, and
 *               `~player_combat_stat` last.
 *   effects     content's own clearers, the list death.rs2 runs on respawn:
 *               `~clear_poison`, `~clear_venom`, `~cure_disease`,
 *               `~antifire_on_death`, `~prayer_deactivate_all`,
 *               `~clear_pk_skull`, `~imbued_heart_on_death`,
 *               `~combat_death_clear_queues` (the personal hit queues,
 *               raids' included), plus `~sa_reset` (special attack 100%).
 *               Then g_reset_character_varps / _varbits / _timers / _queues
 *               below: the timed potion and spell effects death.rs2 does not
 *               clear, read off the consumption and combat scripts.
 *   stats       every skill's current level back to its base (boosts AND
 *               drains), Hitpoints and Prayer full; run energy full; the
 *               stun countdown zeroed.
 * WHAT IT LEAVES: the bank, quest progress (every perm varp not named below),
 * the base levels and xp, the position (but see raids), appearance, god mode,
 * friends, the POH and sailing state.
 *
 * `home` also teleports to the new-character home tile (g_home_x/z, level 0).
 * `fixture <name>` is reset_character_apply_fixture below.
 *
 * Every clearer is resolved by name; one this pack does not declare is named
 * in the reply's "missing" list rather than skipped in silence.
 */
struct ResetCharacterTally
{
    int backpack_slots;
    int worn_slots;
    int stats_restored;
    int vars_cleared;
    int timers_cleared;
    int queues_cleared;
    int procs_run;
    char raids_left[64];
    char missing[320];
};

static void
reset_character_append(
    char* list,
    size_t capacity,
    const char* word)
{
    size_t used;

    assert(list);
    assert(word);
    used = strlen(list);
    snprintf(list + used, capacity - used, "%s%s", used ? " " : "", word);
}

static int
reset_character_proc(
    struct ToriRSServer* srv,
    const char* proc,
    struct ResetCharacterTally* tally)
{
    char name[96];

    assert(srv);
    assert(proc);
    assert(tally);
    snprintf(name, sizeof(name), "[proc,%s]", proc);
    if( !srv->scripts_ok || !SSVM_ProviderGetByName(srv->scripts, name) )
    {
        reset_character_append(tally->missing, sizeof(tally->missing), name);
        return 0;
    }
    ToriRSServer_ScriptsRunProc(srv, name, NULL, 0);
    tally->procs_run++;
    return 1;
}

/* Varps a timed effect holds, from the content that sets them. */
static const char* const g_reset_character_varps[] = {
    /* consumption/energy_potion.rs2 (stamina) */
    "varp_torirs_stamina_ticks_left",
    /* consumption/cox_potion.rs2, inferno_potions.rs2 (overloads) */
    "varp_torirs_overload_ticks_left",
    "varp_torirs_blighted_overload_ticks_left",
    /* consumption/divine_potion.rs2 */
    "varp_torirs_divine_hold_defence",
    "varp_torirs_divine_hold_left",
    "varp_torirs_divine_combat_hold_left",
    "varp_torirs_divine_potion_attack",
    "varp_torirs_divine_potion_defence",
    "varp_torirs_divine_potion_hold_left",
    "varp_torirs_divine_potion_magic",
    "varp_torirs_divine_potion_strength",
    /* prayer_potion.rs2, restore_potion.rs2, skill_prayer drain */
    "varp_torirs_prayer_regen_ticks_left",
    "varp_torirs_prayer_enhance_ticks_left",
    "varp_torirs_prayer_drain_counter",
    "varp_torirs_prayer_drain_effect",
    /* varlamore_potion.rs2, hunter_meat.rs2 */
    "varp_torirs_menaphite_remedy_ticks_left",
    "varp_torirs_hunter_meat_secondary_effect",
    "varp_torirs_hunter_meat_secondary_heal",
    /* skill_combat npc_combat_magic.rs2 (freeze), skill_magic magic.rs2
     * (teleblock), lunar vengeance */
    "varp_torirs_frozen",
    "varp_torirs_teleblock",
    "varp_torirs_vengeance_active",
    "varp_torirs_vengeance_ready",
    /* The Theatre's per-raid registers (tob.rs2 `~tob_debug_reset`). */
    "varp_torirs_tob_points",
    "varp_torirs_tob_supply_1",
    "varp_torirs_tob_supply_2",
    "varp_torirs_tob_stamina_bought",
    "varp_torirs_tob_died_in",
    "varp_torirs_tob_raid_deaths",
    "varp_torirs_tob_damage_dealt",
};

static const char* const g_reset_character_varbits[] = {
    "varbit_stamina_active",
};

/* The `[timer,...]` each of those effects ticks on (cleartimer'd by name in
 * the same consumption scripts). */
static const char* const g_reset_character_timers[] = {
    "stamina_expire",      "overload_reapply_t1",  "overload_reapply_t2",
    "overload_reapply_t3", "blighted_overload_reapply",
    "divine_hold",         "divine_combat_hold",   "divine_potion_hold",
    "prayer_enhance_tick", "prayer_regen",         "menaphite_remedy",
    "hunter_meat_secondary",
};

static const char* const g_reset_character_queues[] = {
    "blighted_overload_damage",
    "cox_overload_damage",
};

static void
reset_character_var(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    enum ToriRSServerPackKind kind,
    const char* symbol,
    struct ResetCharacterTally* tally)
{
    int id = ToriRSServer_ContentSymbol(kind, symbol);

    if( id < 0 )
    {
        reset_character_append(tally->missing, sizeof(tally->missing), symbol);
        return;
    }
    if( kind == TORIRSSERVER_PACK_VARBIT )
    {
        if( ToriRSServer_VarbitGet(player, id) == 0 )
            return;
        ToriRSServer_VarbitSetOn(srv, player, id, 0);
    }
    else
    {
        assert(ToriRSServer_VarpSlot(id) >= 0);
        if( ToriRSServer_Varp(player, id) == 0 )
            return;
        ToriRSServer_WorldSetVarpOn(srv, player, id, 0);
    }
    tally->vars_cleared++;
}

/* `cleartimer` / `clearqueue` by name: SS_OP_CLEARTIMER / SS_OP_CLEARQUEUE's
 * own loops, keyed on the script the name resolves to. */
static void
reset_character_script_entries(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int is_queue,
    const char* name,
    struct ResetCharacterTally* tally)
{
    char script_name[96];
    const struct SSVM_Script* script = NULL;

    if( srv->scripts_ok )
    {
        snprintf(script_name, sizeof(script_name), is_queue ? "[queue,%s]" : "[timer,%s]", name);
        script = SSVM_ProviderGetByName(srv->scripts, script_name);
        if( !script && !is_queue )
        {
            snprintf(script_name, sizeof(script_name), "[softtimer,%s]", name);
            script = SSVM_ProviderGetByName(srv->scripts, script_name);
        }
    }
    if( !script )
    {
        reset_character_append(tally->missing, sizeof(tally->missing), name);
        return;
    }
    if( is_queue )
    {
        for( int i = 0; i < TORIRSSERVER_QUEUE_MAX; i++ )
            if( player->queue[i].active && player->queue[i].script_id == script->id )
            {
                player->queue[i].active = 0;
                tally->queues_cleared++;
            }
        return;
    }
    for( int i = 0; i < TORIRSSERVER_TIMER_MAX; i++ )
        if( player->timers[i].active && player->timers[i].script_id == script->id )
        {
            player->timers[i].active = 0;
            tally->timers_cleared++;
        }
}

static void
reset_character_leave_raid(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* active_varp,
    const char* leave_proc,
    const char* raid_name,
    struct ResetCharacterTally* tally)
{
    int id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP, active_varp);

    if( id < 0 )
    {
        reset_character_append(tally->missing, sizeof(tally->missing), active_varp);
        return;
    }
    assert(ToriRSServer_VarpSlot(id) >= 0);
    if( ToriRSServer_Varp(player, id) == 0 )
        return;
    if( reset_character_proc(srv, leave_proc, tally) )
        reset_character_append(tally->raids_left, sizeof(tally->raids_left), raid_name);
}

static void
reset_character_clean(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    struct ResetCharacterTally* tally)
{
    static const char* const gear_procs[] = {
        "update_bas",
        "combat_weapon_category_sync",
        "equipment_refresh",
    };
    static const char* const effect_procs[] = {
        "clear_poison",          "clear_venom",           "cure_disease",
        "antifire_on_death",     "prayer_deactivate_all", "clear_pk_skull",
        "imbued_heart_on_death", "combat_death_clear_queues", "sa_reset",
    };
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();
    struct ToriRSServerContainer* row;
    size_t i;

    assert(srv);
    assert(player);
    assert(tally);
    assert(srv->active_player == player);
    memset(tally, 0, sizeof(*tally));

    reset_character_leave_raid(srv, player, "varp_torirs_tob_active", "tob_leave", "Theatre", tally);
    reset_character_leave_raid(srv, player, "varp_torirs_cox_active", "cox_leave", "Chambers", tally);
    reset_character_leave_raid(srv, player, "varp_torirs_toa_active", "toa_leave", "Tombs", tally);
    cheat_teleport_stop_action(srv, player);

    row = ToriRSServer_ContainerResolve(srv, player, ids->inv_backpack);
    if( row )
    {
        assert(row->items);
        for( int slot = 0; slot < row->slots; slot++ )
        {
            if( row->items[slot].obj_id < 0 )
                continue;
            ToriRSServer_ContainerClearSlot(row, slot);
            tally->backpack_slots++;
        }
    }
    else
        reset_character_append(tally->missing, sizeof(tally->missing), "backpack");

    row = ToriRSServer_ContainerResolve(srv, player, ids->inv_worn);
    if( row )
    {
        assert(row->items);
        for( int slot = 0; slot < row->slots; slot++ )
        {
            if( row->items[slot].obj_id < 0 )
                continue;
            ToriRSServer_ContainerClearSlot(row, slot);
            tally->worn_slots++;
        }
    }
    else
        reset_character_append(tally->missing, sizeof(tally->missing), "worn");

    for( i = 0; i < sizeof(gear_procs) / sizeof(gear_procs[0]); i++ )
        reset_character_proc(srv, gear_procs[i], tally);
    for( i = 0; i < sizeof(effect_procs) / sizeof(effect_procs[0]); i++ )
        reset_character_proc(srv, effect_procs[i], tally);
    for( i = 0; i < sizeof(g_reset_character_varps) / sizeof(g_reset_character_varps[0]); i++ )
        reset_character_var(srv, player, TORIRSSERVER_PACK_VARP, g_reset_character_varps[i], tally);
    for( i = 0; i < sizeof(g_reset_character_varbits) / sizeof(g_reset_character_varbits[0]); i++ )
        reset_character_var(
            srv, player, TORIRSSERVER_PACK_VARBIT, g_reset_character_varbits[i], tally);
    for( i = 0; i < sizeof(g_reset_character_timers) / sizeof(g_reset_character_timers[0]); i++ )
        reset_character_script_entries(srv, player, 0, g_reset_character_timers[i], tally);
    for( i = 0; i < sizeof(g_reset_character_queues) / sizeof(g_reset_character_queues[0]); i++ )
        reset_character_script_entries(srv, player, 1, g_reset_character_queues[i], tally);

    /* Last, so no clearer above can leave a stat off its base: boosts and
     * drains both go, Hitpoints and Prayer come back full. */
    for( int stat = 0; stat < TORIRSSERVER_STAT_COUNT; stat++ )
    {
        if( stat == TORIRSSERVER_STAT_HITPOINTS )
            continue;
        if( player->stat_boosted[stat] == player->stat_level[stat] )
            continue;
        player->stat_boosted[stat] = player->stat_level[stat];
        ToriRSServer_CombatStatMark(player, stat);
        tally->stats_restored++;
    }
    if( player->hitpoints != player->stat_level[TORIRSSERVER_STAT_HITPOINTS] )
        tally->stats_restored++;
    player->hitpoints = player->stat_level[TORIRSSERVER_STAT_HITPOINTS];
    ToriRSServer_CombatSyncHitpoints(player);
    player->run_energy = TORIRSSERVER_RUN_ENERGY_MAX;
    player->stun_ticks = 0;
    reset_character_proc(srv, "player_combat_stat", tally);
}

/*
 * `::resetcharacter fixture <name>`: what a fresh account of that fixture
 * would have, applied to the live character in place. A fresh login is
 * ToriRSServer_PlayerInit's defaults, then ToriRSServer_LoadPlayer over them
 * (a fixture states only the keys it needs), then [login]'s
 * `~newplayer_setup` (stats, world state, the starter kit). In place, after
 * the clean reset above:
 *   1. the fresh baseline: the bank emptied, every perm varp zeroed (quest
 *      progress included: a fresh account has none), every stat level 1;
 *   2. the fixture's [player] position / run energy / run toggle, [varps],
 *      [stats], [inv], [worn] and [bank] rows, written through the live
 *      paths (teleport, WorldSetVarpOn, ContainerSet) so the client sees
 *      them without a relog;
 *   3. `~newplayer_setup`, which runs because step 1 zeroed its perm
 *      `%varp_torirs_newplayer_seeded` -- exactly as on a first login.
 * What still DIFFERS from a fresh login (stated in the reply): temp-scope
 * varps keep this session's values; appearance, display name, POH, sailing,
 * the random stream and chat modes are the live character's; and the other
 * [login] steps (session timers, interface mounts) are not re-run. Sections
 * the fixture holds that are not applied in place are named.
 */
#define RESET_CHARACTER_FIXTURE_VARPS 512

static int
reset_character_fixture_path(
    const char* name,
    char* out,
    size_t capacity)
{
    const char* dirs[5];
    const char* suffix;

    assert(name);
    assert(out);
    dirs[0] = getenv("TORIRSSERVER_FIXTURES");
    dirs[1] = "test/quests/fixtures";
    dirs[2] = "test/raids/fixtures";
    dirs[3] = "../test/quests/fixtures";
    dirs[4] = "../test/raids/fixtures";
    suffix = strstr(name, ".ini") ? "" : ".ini";
    for( int i = 0; i < 5; i++ )
    {
        FILE* file;

        if( !dirs[i] || !dirs[i][0] )
            continue;
        snprintf(out, capacity, "%s/%s%s", dirs[i], name, suffix);
        file = fopen(out, "rb");
        if( file )
        {
            fclose(file);
            return 1;
        }
    }
    return 0;
}

static char*
reset_character_trim(char* text)
{
    char* end;

    assert(text);
    while( *text == ' ' || *text == '\t' )
        text++;
    end = text + strlen(text);
    while( end > text && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' ||
                          end[-1] == '\n') )
        *--end = '\0';
    return text;
}

struct ResetCharacterFixtureItem
{
    int inv_id;
    int slot;
    int obj_id;
    int count;
};

static int
reset_character_apply_fixture(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* path,
    char* note,
    size_t note_capacity)
{
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();
    FILE* file;
    char line[512];
    char section[64] = { 0 };
    char skipped[160] = { 0 };
    int varp_ids[RESET_CHARACTER_FIXTURE_VARPS];
    int varp_values[RESET_CHARACTER_FIXTURE_VARPS];
    int varp_count = 0;
    int stat_xp[TORIRSSERVER_STAT_COUNT];
    int stat_boosted[TORIRSSERVER_STAT_COUNT];
    int stat_count = 0;
    struct ResetCharacterFixtureItem items[TORIRSSERVER_INV_SLOTS * 2 + 64];
    int item_count = 0;
    int x = g_home_x;
    int z = g_home_z;
    int level = 0;
    int run_energy = TORIRSSERVER_RUN_ENERGY_MAX;
    int run_toggle = player->run_toggle;
    int perm_zeroed = 0;
    int bank_cleared = 0;
    int seeded;
    struct ToriRSServerContainer* row;

    assert(srv);
    assert(player);
    assert(path);
    assert(note);
    for( int stat = 0; stat < TORIRSSERVER_STAT_COUNT; stat++ )
        stat_xp[stat] = -1;

    file = fopen(path, "rb");
    if( !file )
        return 0;
    while( fgets(line, sizeof(line), file) )
    {
        char* text = reset_character_trim(line);
        char* equals;
        char* key;
        char* value;

        if( text[0] == '\0' || text[0] == ';' || text[0] == '#' )
            continue;
        if( text[0] == '[' )
        {
            char* close = strchr(text, ']');

            if( close )
                *close = '\0';
            snprintf(section, sizeof(section), "%s", text + 1);
            if( strcmp(section, "player") != 0 && strcmp(section, "varps") != 0 &&
                strcmp(section, "stats") != 0 && strcmp(section, "inv") != 0 &&
                strcmp(section, "worn") != 0 && strcmp(section, "bank") != 0 )
                reset_character_append(skipped, sizeof(skipped), section);
            continue;
        }
        equals = strchr(text, '=');
        if( !equals )
            continue;
        *equals = '\0';
        key = reset_character_trim(text);
        value = reset_character_trim(equals + 1);
        if( strcmp(section, "player") == 0 )
        {
            if( strcmp(key, "x") == 0 )
                x = atoi(value);
            else if( strcmp(key, "z") == 0 )
                z = atoi(value);
            else if( strcmp(key, "level") == 0 )
                level = atoi(value);
            else if( strcmp(key, "run_energy") == 0 )
                run_energy = atoi(value);
            else if( strcmp(key, "run_toggle") == 0 )
                run_toggle = atoi(value) != 0;
        }
        else if( strcmp(section, "varps") == 0 )
        {
            /* By name, as a save spells it (an old fixture's number still
             * resolves). */
            int varp = ToriRSServer_SaveId(TORIRSSERVER_PACK_VARP, key);

            if( ToriRSServer_VarpSlot(varp) >= 0 &&
                varp_count < RESET_CHARACTER_FIXTURE_VARPS )
            {
                varp_ids[varp_count] = varp;
                varp_values[varp_count] = atoi(value);
                varp_count++;
            }
        }
        else if( strcmp(section, "stats") == 0 )
        {
            int stat = atoi(key);
            int a = 1;
            int b = 1;
            int c = 0;
            int n = sscanf(value, "%d %d %d", &a, &b, &c);

            if( stat < 0 || stat >= TORIRSSERVER_STAT_COUNT )
                continue;
            /* torirs_server_save.c SAVE_STATS: `<boosted> <xp_tenths>`, or
             * the legacy `<level> <boosted> <xp_tenths>`. */
            if( n == 3 )
            {
                stat_boosted[stat] = b;
                stat_xp[stat] = c;
            }
            else if( n == 2 )
            {
                stat_boosted[stat] = a;
                stat_xp[stat] = b;
            }
        }
        else if( strcmp(section, "inv") == 0 || strcmp(section, "worn") == 0 ||
                 strcmp(section, "bank") == 0 )
        {
            int obj_id = -1;
            int count = 0;
            char obj[128];

            if( item_count >= (int)(sizeof(items) / sizeof(items[0])) )
                continue;
            if( sscanf(value, "%127s %d", obj, &count) != 2 || count <= 0 )
                continue;
            obj_id = ToriRSServer_SaveId(TORIRSSERVER_PACK_OBJ, obj);
            if( obj_id < 0 )
                continue;
            items[item_count].inv_id = strcmp(section, "inv") == 0    ? ids->inv_backpack
                                       : strcmp(section, "worn") == 0 ? ids->inv_worn
                                                                      : ids->inv_bank;
            items[item_count].slot = atoi(key);
            items[item_count].obj_id = obj_id;
            items[item_count].count = count;
            item_count++;
        }
    }
    fclose(file);

    /* 1. The fresh baseline. */
    ToriRSServer_WorldTeleport(srv, level, x, z);
    row = ToriRSServer_ContainerResolve(srv, player, ids->inv_bank);
    if( row )
    {
        assert(row->items);
        for( int slot = 0; slot < row->slots; slot++ )
        {
            if( row->items[slot].obj_id < 0 )
                continue;
            ToriRSServer_ContainerClearSlot(row, slot);
            bank_cleared++;
        }
    }
    for( int slot = 0; slot < TORIRSSERVER_VARP_SLOTS; slot++ )
    {
        int const varp = ToriRSServer_VarpAtSlot(slot);
        const struct ToriRSServerVarpDef* def;

        if( varp < 0 )
            continue;
        if( ToriRSServer_Varp(player, varp) == ToriRSServer_WorldVarpDefault(varp) )
            continue;
        def = ToriRSServer_ContentVarp(varp);
        if( !def || !def->scope_perm )
            continue;
        ToriRSServer_WorldSetVarpOn(srv, player, varp, ToriRSServer_WorldVarpDefault(varp));
        perm_zeroed++;
    }
    for( int stat = 0; stat < TORIRSSERVER_STAT_COUNT; stat++ )
        ToriRSServer_CombatSetLevel(player, stat, 1);

    /* 2. The fixture's own rows. */
    for( int i = 0; i < varp_count; i++ )
        ToriRSServer_WorldSetVarpOn(srv, player, varp_ids[i], varp_values[i]);
    for( int stat = 0; stat < TORIRSSERVER_STAT_COUNT; stat++ )
    {
        int xp;

        if( stat_xp[stat] < 0 )
            continue;
        xp = ToriRSServer_CombatClampXp(stat_xp[stat]);
        player->stat_xp_tenths[stat] = xp;
        player->stat_level[stat] = ToriRSServer_CombatLevelForXp(xp / 10);
        player->stat_boosted[stat] = stat_boosted[stat];
        if( stat == TORIRSSERVER_STAT_HITPOINTS )
        {
            player->hitpoints = stat_boosted[stat];
            ToriRSServer_CombatSyncHitpoints(player);
        }
        ToriRSServer_CombatStatMark(player, stat);
        stat_count++;
    }
    for( int i = 0; i < item_count; i++ )
    {
        row = ToriRSServer_ContainerResolve(srv, player, items[i].inv_id);
        if( !row || items[i].slot < 0 || items[i].slot >= row->slots )
            continue;
        ToriRSServer_ContainerSet(row, items[i].slot, items[i].obj_id, items[i].count);
    }
    player->run_energy = run_energy;
    player->run_toggle = run_toggle;
    ToriRSServer_WorldSetVarpOn(
        srv, player, ToriRSServer_WorldVarp("varp_option_run"), player->run_toggle);

    /* 3. [login]'s first-login step, armed by the zeroed seeded varp. */
    seeded = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP, "varp_torirs_newplayer_seeded");
    if( seeded >= 0 && ToriRSServer_Varp(player, seeded) != 0 )
        ToriRSServer_WorldSetVarpOn(srv, player, seeded, 0);
    ToriRSServer_ScriptsRunProc(srv, "[proc,newplayer_setup]", NULL, 0);
    ToriRSServer_ScriptsRunProc(srv, "[proc,update_bas]", NULL, 0);
    ToriRSServer_ScriptsRunProc(srv, "[proc,equipment_refresh]", NULL, 0);
    ToriRSServer_ScriptsRunProc(srv, "[proc,player_combat_stat]", NULL, 0);

    snprintf(note, note_capacity,
             " Fixture %s at %d,%d,%d: bank %d emptied, %d perm varp(s) zeroed, %d varp(s) "
             "%d stat(s) %d item(s) applied, newplayer_setup run. Differs from a fresh "
             "login: temp varps, appearance, name, POH, sailing kept%s%s.",
             path, x, z, level, bank_cleared, perm_zeroed, varp_count, stat_count, item_count,
             skipped[0] ? "; not applied: " : "", skipped);
    return 1;
}

/*
 * The C diagnostic ladder `handle_cheat` runs once content has declined the
 * line -- lifted out of it whole, and now with a verdict instead of `void`.
 *
 * Two callers need exactly this, and before the split only one of them could
 * have it: `handle_cheat` answers a CLIENT_CHEAT packet, while a quest test
 * (`t.cheat`, src/plugin/torirs_plugin_drive.c DriveCore_Cheat) already holds
 * `srv` and has no socket to answer on. `t.cheat` used to call
 * `ToriRSServer_RunDebugprocForTest` alone, which meant every command below --
 * `::give`, `::setlevel`, `::spawn`, `::wield`, `::goto <x> <z> [level]` --
 * answered `no_row` and did nothing at all to a test that asked for it
 * (docs/QUEST_SERVER_CHEATS.md §B). A setup line that silently does nothing is
 * the bug this split exists to kill.
 *
 * The verdict is the debugproc path's own, so one contract covers both halves:
 *   RAN   a branch below was taken (including one that answered "Usage: ...":
 *         the command exists and was understood well enough to refuse)
 *   NONE  nothing matched -- the caller owns "Unknown command", because a
 *         packet says it to the player and a test records it as `no_row`.
 *   FAILED a branch understood the command and refused it -- today only the
 *          two branches this split added, `::setvar` and `::kill`, which is
 *          what lets a test tell "no such variable" from "it worked". Every
 *          branch lifted out of handle_cheat keeps its original verdict, RAN,
 *          including the ones that answer "Usage: ...".
 *
 * Behaviour is unchanged from the body this was cut from: every branch that
 * used to `return;` now returns RAN, and the fall-through that used to `say`
 * "Unknown command" now returns NONE and lets its caller say it.
 */
static enum ToriRSServerTriggerResult
cheat_dispatch(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* text);

/*
 * A practice kit: cheat lines run in order, each dispatched exactly as the
 * packet would dispatch it (content first, then this ladder), so a kit is a
 * list of `::give` / `::wield` / `::setlevel` ... lines and never a second
 * implementation of them. Stops at the first line that did not land: a
 * refusal, an unknown command, or a `::wield` content declined (the cheat
 * answers "sent", so the worn container is read back). `name` is the command
 * the player typed, for the message.
 */
static enum ToriRSServerTriggerResult
cheat_run_kit(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* name,
    const char* const* kit,
    size_t count)
{
    assert(srv);
    assert(player);
    assert(name);
    assert(kit);
    for( size_t i = 0; i < count; i++ )
    {
        enum ToriRSServerTriggerResult line = cheat_dispatch(srv, player, kit[i]);

        if( line != TORIRSSERVER_TRIGGER_RAN )
        {
            say(srv, "::%s: '%s' %s; the kit stopped there.", name, kit[i],
                line == TORIRSSERVER_TRIGGER_NONE ? "is not a command" : "was refused");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( strncmp(kit[i], "wield ", 6) == 0 )
        {
            char suggest[256] = { 0 };
            int wield_obj = cheat_obj_from_name(kit[i] + 6, suggest, sizeof(suggest));
            int worn = 0;

            /* `::wield` answered RAN, so it resolved this same name. */
            assert(wield_obj >= 0);
            for( int slot = 0; slot < TORIRSSERVER_WORN_SLOTS; slot++ )
                if( player->worn[slot].obj_id == wield_obj )
                    worn = 1;
            if( !worn )
            {
                say(srv, "::%s: '%s' was sent and is not worn; the kit stopped there.", name,
                    kit[i]);
                return TORIRSSERVER_TRIGGER_FAILED;
            }
        }
    }
    return TORIRSSERVER_TRIGGER_RAN;
}


/*
 * A hull's right-click op, 0-based (OPWORLDENTITY1..5 at 239+, or the
 * `vesselop <view> <op>` cheat a revision without them still has). The
 * archive-72 op strings are client-side labels; what an op DOES is content's
 * to bind. The engine answers the one op the cache actually authors --
 * "Board", slot 0 on "The Zenith" -- by boarding, and says so for the rest
 * rather than silently eating a click.
 */
static void
vessel_op(
    struct ToriRSServer* srv,
    int view,
    int op)
{
    struct ToriRSServerVessel* vessel = ToriRSServer_VesselByView(srv, view);
    int base_tile_x = 0;
    int base_tile_z = 0;

    if( !vessel )
    {
        say(srv, "That vessel is gone.");
        return;
    }
    if( op == 0 && ToriRSServer_MapInstanceBase(vessel->instance, &base_tile_x, &base_tile_z) )
    {
        /* A rider stands at their OWN plane inside the boat's world, so
         * boarding lands on the plane the walkable deck is authored at --
         * the mirrored config deck plane (plane 1 on every real boat; the
         * plane-0 shell's collision is solid). */
        int deck_level = ToriRSServer_VesselDeckPlane(vessel);

        ToriRSServer_WorldTeleport(srv, deck_level,
                                   base_tile_x + ((vessel->size_x_tiles + 7) / 8) * 4,
                                   base_tile_z + ((vessel->size_z_tiles + 7) / 8) * 4);
        say(srv, "You board the vessel.");
        return;
    }
    say(srv, "Nothing interesting happens.");
}

enum ToriRSServerTriggerResult
ToriRSServer_RunCheatLadder(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* text)
{
    int obj_id = 0;
    int count = 1;
    int tile_x = 0;
    int tile_z = 0;
    int tile_level = 0;
    int npc_type = 0;

    assert(srv);
    assert(player);
    assert(text);

    /*
     * `::setvar` and `::kill`, the quest driver's two missing primitives, are
     * FIRST for one structural reason: the ladder ends in three bare `sscanf`
     * fallbacks (`item %d %d`, `tele %d %d`, `npc %d`) that match on SHAPE and
     * not on a name, so a branch added after them can be swallowed whole by a
     * mistyped argument. Nothing below claims either word.
     */

    if( strncmp(text, "tlnote", 6) == 0 && (text[6] == ' ' || text[6] == '\0') )
    {
        /*
         * `::tlnote <text>` -- a raid plan's state machine names its state
         * (`KILL/12/3`) for the tick log's raider row, which appends it as
         * ` state=<text>` (torirs_server_ticklog.c ticklog_raider_row;
         * owner_nylocas, tools/raid_gate/raid_waves.py names it at a first
         * deviation). No reply: the plan says it on every change and a chat
         * line a change would bury the room's own lines.
         */
        const char* note = text + 6;

        while( *note == ' ' )
            note++;
        snprintf(player->ticklog_note, sizeof(player->ticklog_note), "%s", note);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "checkpoint", 10) == 0 )
    {
        /*
         * `::checkpoint <leg>` -- the quest harness's leg checkpoint
         * (tools/quest_gate/run.py, docs/quest_authoring/relay.md
         * "Checkpoints"): write this player, through the save serialiser in
         * its checkpoint mode, to `<TORIRSSERVER_SAVES>/checkpoints/<leg>.ini`.
         * run.py wraps that file in a manifest, and `run.py <id> --from-leg K`
         * logs the same player back in from it.
         *
         * A checkpoint is PER-PLAYER state only: no npc position, spawned loc,
         * instance, parked script or open interface comes back with it. So it
         * is refused -- FAILED, naming which -- at a point that state would be
         * lost from: a dialogue or interface open, a script parked on the
         * player, or a fight on either side. The leg boundary belongs at a
         * quiet point; the refusal is how an author learns theirs is not one.
         */
        int leg = 0;
        const char* path;

        if( sscanf(text, "checkpoint %d", &leg) != 1 || leg <= 0 )
        {
            say(srv, "Usage: ::checkpoint <leg number, 1 or more>");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( player->chatmodal_group > 0 )
        {
            say(srv, "checkpoint %d refused: a dialogue is open (chat modal interface %d)", leg,
                player->chatmodal_group);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( player->mainmodal_group > 0 || player->sidemodal_group > 0 )
        {
            say(srv, "checkpoint %d refused: an interface is open (main %d, side %d)", leg,
                player->mainmodal_group, player->sidemodal_group);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( player->active_script )
        {
            say(srv, "checkpoint %d refused: a script is parked on the player (a dialogue, "
                     "delay or cutscene is still running)", leg);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( player->combat_target >= 0 )
        {
            /* `combat_target` is an npc slot (torirs_server_combat.c sets it
             * from the attacked npc's slot). */
            int target = player->combat_target;

            if( target < TORIRSSERVER_NPC_MAX && srv->npcs[target].active )
                say(srv, "checkpoint %d refused: the player is in combat (attacking %s, slot %d)",
                    leg, ToriRSServer_NpcInfo(srv->npcs[target].type)->name, target);
            else
                say(srv, "checkpoint %d refused: the player is in combat (attacking slot %d)",
                    leg, target);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( ToriRSServer_CombatSinglesTicksLeft(srv, player) > 0 )
        {
            say(srv, "checkpoint %d refused: the player is in combat (%%lastcombat for %d "
                     "more tick(s))", leg, ToriRSServer_CombatSinglesTicksLeft(srv, player));
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        for( int slot = 0; slot < TORIRSSERVER_NPC_MAX; slot++ )
        {
            const struct ToriRSServerNpc* npc = &srv->npcs[slot];

            if( !npc->active || npc->death_tick >= 0 || npc->combat_target != player->pid )
                continue;
            say(srv, "checkpoint %d refused: the player is in combat (%s is attacking)", leg,
                ToriRSServer_NpcInfo(npc->type)->name);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        path = ToriRSServer_CheckpointPath(leg);
        if( !ToriRSServer_SavePlayerCheckpoint(player, path) )
        {
            say(srv, "checkpoint %d refused: could not write %s", leg, path);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        say(srv, "checkpoint %d written at %d,%d,%d", leg, player->x, player->z, player->level);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "clockskip", 9) == 0 && (text[9] == '\0' || text[9] == ' ') )
    {
        /*
         * `::clockskip <minutes>` -- move this world's wall clock forward
         * (docs/QUEST_SERVER_CHEATS.md, "Grind fast-forwards"). A real-time
         * wait is a grind by another name: Forgettable Tale's kelda patch is
         * four stages of `^forget_kelda_stage_minutes` against `date_minutes`
         * (forget_farming.rs2 [proc,forget_kelda_catchup]), sixteen real
         * minutes no quest run can sit through. Content's own catch-up still
         * does the work -- the softtimer or the next op that calls it -- so
         * the effect a test reads back is the quest's, not the cheat's.
         *
         * Forward only, and bounded: a clock that went backward would make
         * every `date_minutes - stamp` in content (the Home Teleport cooldown,
         * home_teleport.rs2) read negative, and one far past int range would
         * wrap `date_minutes` itself. The skip is world state
         * (`srv->clock_skip_minutes`), never saved: it lasts as long as this
         * server process does.
         *
         * `%date_minutes` (varp 3078, teleport_cooldowns.varp) is the
         * client-visible copy content refreshes once a minute; it is written
         * here too, so the spellbook and a test reading the varp see the new
         * minute at once instead of up to 100 ticks later.
         */
        int minutes = 0;
        int consumed = 0;
        int varp_date_minutes;
        int now_minutes;

        if( sscanf(text, "clockskip %d%n", &minutes, &consumed) != 1 ||
            text[consumed + strspn(text + consumed, " ")] != '\0' )
        {
            say(srv, "Usage: ::clockskip <minutes, 1-%d>", TORIRSSERVER_CLOCK_SKIP_STEP_MAX);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( minutes < 1 || minutes > TORIRSSERVER_CLOCK_SKIP_STEP_MAX )
        {
            say(srv, "::clockskip refused: %d minute(s); the clock only moves forward, 1-%d at a time",
                minutes, TORIRSSERVER_CLOCK_SKIP_STEP_MAX);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( srv->clock_skip_minutes > TORIRSSERVER_CLOCK_SKIP_TOTAL_MAX - minutes )
        {
            say(srv, "::clockskip refused: the world is already %d minute(s) ahead (limit %d)",
                srv->clock_skip_minutes, TORIRSSERVER_CLOCK_SKIP_TOTAL_MAX);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        srv->clock_skip_minutes += minutes;
        now_minutes = (int)(ToriRSServer_WorldRealtimeMs(srv) / 60000LL);
        varp_date_minutes = ToriRSServer_WorldVarp("varp_date_minutes");
        if( varp_date_minutes >= 0 )
            ToriRSServer_WorldSetVarpOn(srv, player, varp_date_minutes, now_minutes);
        fprintf(stderr, "torirsserver: clockskip +%d minute(s), world clock %d minute(s) ahead\n",
                minutes, srv->clock_skip_minutes);
        say(srv, "Clock skipped %d minute(s): date_minutes %d, %d minute(s) ahead of real time.",
            minutes, now_minutes, srv->clock_skip_minutes);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "setvar ", 7) == 0 )
    {
        /*
         * `::setvar <varp|varbit> <value|^constant>` — write one named
         * variable through the same setter the `%var =` opcode uses, so the
         * write transmits to the client and runs its listeners exactly as a
         * script's own assignment does.
         *
         * Why the engine needs it at all: there is no generic
         * `[debugproc,setvar]` in the content tree and there never has been
         * (docs/QUEST_SERVER_CHEATS.md §D) — quests ship narrow, hand-written
         * `..._pass_<step>` debugprocs instead, one per quest, each writing
         * its own varp. A suite of 179 quest tests cannot wait for 179 of
         * those, and every one of them would be a second copy of the stage
         * numbering the quest already declares.
         *
         * An EXACT name wins in either pack before any pack may guess: the
         * varbit pack's exact name first, then the varp pack's, and only then
         * the substring rungs (varp, then varbit). A quest's progress variable
         * is as often a varbit (`agrith_quest`, `cowquest`) as a varp
         * (`cookquest`), and a substring guess in the varp pack used to
         * answer before the varbit pack was asked at all -- see
         * `cheat_var_exact`. The two packs share no name today; if they ever
         * do, the varbit is the narrower write and wins. `^constant` is what
         * makes the command writable in a test -- `::setvar cookquest
         * ^cook_started`, never `::setvar cookquest 1`.
         */
        char name[64] = { 0 };
        char value_text[64] = { 0 };
        char suggest[256] = { 0 };
        int value = 0;
        int id;
        int exact_varbit;
        int exact_varp;

        if( sscanf(text, "setvar %63s %63s", name, value_text) != 2 )
        {
            say(srv, "Usage: ::setvar <varp|varbit> <value|^constant>");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( !cheat_var_value_from_text(value_text, &value) )
        {
            say(srv, "::setvar: '%s' is not a number and no .constant declares it.",
                value_text);
            return TORIRSSERVER_TRIGGER_FAILED;
        }

        exact_varbit = cheat_var_exact(TORIRSSERVER_PACK_VARBIT, name);
        exact_varp = exact_varbit >= 0 ? -1 : cheat_var_exact(TORIRSSERVER_PACK_VARP, name);
        if( exact_varbit >= 0 )
            id = -1;
        else if( exact_varp >= 0 )
            id = exact_varp;
        else
            id = cheat_varp_from_name(name, suggest, sizeof(suggest));
        if( id >= 0 )
        {
            /*
             * A varp that carries varbits must not be written whole — the
             * write would clear every OTHER bit range based on it, which is
             * the silent corruption `ToriRSServer_VarbitCarrierBits` exists to
             * report. Refuse and name the carrier rather than doing it.
             */
            if( ToriRSServer_VarbitCarrierBits(id) > 0 )
            {
                say(srv, "::setvar: varp %s (%d) carries varbits; name the varbit instead.",
                    name, id);
                return TORIRSSERVER_TRIGGER_FAILED;
            }
            ToriRSServer_WorldSetVarpOn(srv, player, id, value);
            say(srv, "Set varp %s (%d) = %d.", name, id, value);
            return TORIRSSERVER_TRIGGER_RAN;
        }

        if( exact_varbit >= 0 )
            id = exact_varbit;
        else
        {
            char varbit_suggest[256] = { 0 };

            /* A varp miss's candidates are kept when the varbit pack has
             * none of its own, so an ambiguous name still lists them. */
            id = cheat_varbit_from_name(name, varbit_suggest, sizeof(varbit_suggest));
            if( varbit_suggest[0] )
                snprintf(suggest, sizeof(suggest), "%s", varbit_suggest);
        }
        if( id >= 0 )
        {
            if( ToriRSServer_VarbitSetOn(srv, player, id, value) < 0 )
            {
                say(srv, "::setvar: varbit %s (%d) is not in this cache.", name, id);
                return TORIRSSERVER_TRIGGER_FAILED;
            }
            say(srv, "Set varbit %s (%d) = %d.", name, id, value);
            return TORIRSSERVER_TRIGGER_RAN;
        }

        if( suggest[0] )
            say(srv, "Which %s? %s", name, suggest);
        else
            say(srv, "::setvar: no varp or varbit is named '%s'.", name);
        return TORIRSSERVER_TRIGGER_FAILED;
    }

    if( strncmp(text, "transmog", 8) == 0 && (text[8] == '\0' || text[8] == ' ') )
    {
        /*
         * `::transmog <npc_symbol>` / `::transmog off` — draw the caller as
         * that npc, or as himself again: exactly what `p_transmogrify` does
         * (SS_OP_P_TRANSMOGRIFY in torirs_server_scripts.c sets the same field
         * and the same appearance mask), so the appearance block carries the
         * 0xffff entry and the npc id. LostCity has it as content,
         * `[debugproc,transmogrify](npc $npc)` in quest_mm's
         * ape_atoll_dungeon.rs2:182; on the ladder it reaches any npc for
         * every quest or minigame that transmogs the player. It changes the
         * body only: the stance stays whatever the content set, as with the
         * script op.
         */
        char arg[64] = { 0 };
        char suggest[256] = { 0 };
        int type;

        if( sscanf(text, "transmog %63s", arg) != 1 )
        {
            say(srv, "Usage: ::transmog <npc_name> | ::transmog off");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( strcmp(arg, "off") == 0 )
        {
            if( player->transmog_npc != -1 )
            {
                player->transmog_npc = -1;
                player->masks |= TORIRSSERVER_PMASK_APPEARANCE;
            }
            say(srv, "Transmog cleared.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        type = cheat_npc_from_name(arg, suggest, sizeof(suggest));
        if( type < 0 )
        {
            if( suggest[0] )
                say(srv, "Which %s? %s", arg, suggest);
            else
                say(srv, "No npc named '%s'.", arg);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( player->transmog_npc != type )
        {
            player->transmog_npc = type;
            player->masks |= TORIRSSERVER_PMASK_APPEARANCE;
        }
        say(srv, "Transmogrified into %s (npc %d).", arg, type);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "kill ", 5) == 0 )
    {
        /*
         * `::kill <npc_symbol> [radius]` — lethal damage to the nearest
         * matching npc, through `ToriRSServer_CombatHitNpc` and therefore
         * through the ordinary death path: hitpoints reach 0, `npc_queue(3)`
         * is armed, `npc_death_step` walks QUEUED → ARRIVE → CORPSE, and it is
         * at CORPSE that `ToriRSServer_WorldNpcDied` fires `[ai_queue3,<type>]`
         * (torirs_server_world.c's own `WorldNpcDied`). That trigger is where
         * 494 drop tables AND every quest boss's varp advance hang, so a kill
         * that skipped it would prove nothing a quest test wants to know.
         *
         * NOT `npc_del`, and not a direct `hitpoints = 0`: both reach a world
         * with the npc gone and neither runs a line of the content that was
         * supposed to notice.
         *
         * A radius, not the whole world: `::kill man` in Lumbridge must mean
         * the man in front of you, the same way `::fight` with no slot does.
         * The default is deliberately small for that reason.
         */
        char arg[64] = { 0 };
        char suggest[256] = { 0 };
        int radius = 15;
        int type;
        int slot = -1;
        int best = -1;
        int splat;

        if( sscanf(text, "kill %63s %d", arg, &radius) < 1 )
        {
            say(srv, "Usage: ::kill <npc_name> [radius]");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( radius < 1 )
            radius = 1;

        type = cheat_npc_from_name(arg, suggest, sizeof(suggest));
        if( type < 0 )
        {
            if( suggest[0] )
                say(srv, "Which %s? %s", arg, suggest);
            else
                say(srv, "No npc named '%s'.", arg);
            return TORIRSSERVER_TRIGGER_FAILED;
        }

        for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
        {
            struct ToriRSServerNpc* npc = &srv->npcs[i];
            int dx;
            int dz;
            int distance;

            if( !npc->active || npc->death_tick >= 0 || npc->level != player->level )
                continue;
            if( npc->type != type || npc->hitpoints <= 0 )
                continue;
            dx = npc->x > player->x ? npc->x - player->x : player->x - npc->x;
            dz = npc->z > player->z ? npc->z - player->z : player->z - npc->z;
            distance = dx > dz ? dx : dz;
            if( distance > radius )
                continue;
            if( best < 0 || distance < best )
            {
                best = distance;
                slot = i;
            }
        }
        if( slot < 0 )
        {
            say(srv, "No live %s within %d tiles.", arg, radius);
            return TORIRSSERVER_TRIGGER_FAILED;
        }

        /* `CombatHitNpc` clamps the amount to the npc's remaining hitpoints, so
         * one oversized hit is exactly one killing blow and the splat carries
         * the real number. The fallback id is rev-230's ordinary damage splat,
         * the same one the combat selftests assert. */
        splat = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_HITSPLAT, "hitsplat_damage");
        if( splat < 0 )
            splat = 28;
        ToriRSServer_CombatHitNpc(srv, slot, splat, srv->npcs[slot].hitpoints);
        say(srv, "Killed %s (slot %d, %d tiles).",
            ToriRSServer_NpcInfoKnown(type) ? ToriRSServer_NpcInfo(type)->name : arg,
            slot, best);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    /* The word exactly, not a prefix of it: this branch has a BARE form
     * (`::passive` lists what is held), so it cannot use the trailing
     * space `kill ` and `setvar ` are guarded with, and without the test
     * below `::passivexyz goblin` would read as `::passive xyz`. */
    if( strncmp(text, "passive", 7) == 0 && (text[7] == '\0' || text[7] == ' ') )
    {
        /*
         * `::passive <npc_symbol>` -- this npc TYPE stops starting fights, for
         * the rest of the session. `::passive off <npc_symbol>` puts it back,
         * `::passive off` puts every one of them back, and bare `::passive`
         * says which types are held.
         *
         * Why the engine needs it, in the words of the run it came from: the
         * shade hunt in Shades of Mort'ton is five kills on a street the four
         * Afflicted types (`mort_afflicted_man`, `_man2`, `_woman`, `_woman2`,
         * huntmode=aggressive, huntrange 5, level 34) wander. Mort'ton is
         * SINGLE-WAY, so one Afflicted that aggresses claims the player for
         * eight ticks past her last swing, and every Attack on a Loar Shadow
         * in that window is refused by the engine's own rule with "I'm already
         * under attack." Twenty rounds of the hunt loop landed two kills of
         * five and the chat pane was eight copies of that line.
         *
         * A real player has two answers and the driver has neither. He walks
         * around her -- the driver's pathing aims at a tile, not at a street --
         * or he is over combat level 68, where `maybe_aggress`'s `level * 2`
         * rule makes every Afflicted in town ignore him; the fixture's
         * character is not, and levelling him past the quest's own difficulty
         * to dodge a wandering npc would be a test that no longer tests the
         * fight it is driving.
         *
         * So: a TEST AFFORDANCE, named after what it does to the npc and not
         * after the quest that wanted it, and scoped to a TYPE because the npc
         * pool is a window that retires the Mort'ton spawns while the setup
         * line runs in Lumbridge (see `passive_npc_types` in torirs_server.h).
         * It is NOT a content change: `maps/multiway.csv` says Mort'ton is
         * single-way and OldSchool agrees, so the zone set is right and the
         * driver is what needs the help.
         *
         * Deliberately NOT `huntmode`: `npc_sethuntmode` is content's opcode
         * and an npc it has touched would be overwritten by this, or this by
         * it, with no way to tell which. A set of types beside the world is a
         * fact only the cheat writes.
         */
        char arg[64] = { 0 };
        char arg2[64] = { 0 };
        char suggest[256] = { 0 };
        int args = sscanf(text, "passive %63s %63s", arg, arg2);
        int off = args >= 1 && strcmp(arg, "off") == 0;
        const char* name = off ? arg2 : arg;
        int type;
        int broken;

        if( args < 1 )
        {
            if( srv->passive_npc_type_count == 0 )
            {
                say(srv, "::passive - nothing is passive. Usage: ::passive <npc_name>");
                return TORIRSSERVER_TRIGGER_RAN;
            }
            for( int i = 0; i < srv->passive_npc_type_count; i++ )
            {
                int held = srv->passive_npc_types[i];

                say(srv, "Passive: %s (%d).",
                    ToriRSServer_NpcInfoKnown(held) ? ToriRSServer_NpcInfo(held)->name : "?",
                    held);
            }
            return TORIRSSERVER_TRIGGER_RAN;
        }

        /* `::passive off` with no name: the whole table, which is what a test
         * ending its own setup wants rather than one line per type it named. */
        if( off && args < 2 )
        {
            int held = srv->passive_npc_type_count;

            for( int i = 0; i < held; i++ )
                cheat_passive_break_off(srv, srv->passive_npc_types[i]);
            srv->passive_npc_type_count = 0;
            say(srv, "Passive: cleared %d type(s).", held);
            return TORIRSSERVER_TRIGGER_RAN;
        }

        type = cheat_npc_from_name(name, suggest, sizeof(suggest));
        if( type < 0 )
        {
            if( suggest[0] )
                say(srv, "Which %s? %s", name, suggest);
            else
                say(srv, "No npc named '%s'.", name);
            return TORIRSSERVER_TRIGGER_FAILED;
        }

        if( off )
        {
            int found = -1;

            for( int i = 0; i < srv->passive_npc_type_count; i++ )
            {
                if( srv->passive_npc_types[i] == type )
                    found = i;
            }
            if( found < 0 )
            {
                say(srv, "::passive: %s (%d) was not passive.", name, type);
                return TORIRSSERVER_TRIGGER_FAILED;
            }
            srv->passive_npc_types[found] =
                srv->passive_npc_types[srv->passive_npc_type_count - 1];
            srv->passive_npc_type_count--;
            say(srv, "%s (%d) is aggressive again.",
                ToriRSServer_NpcInfoKnown(type) ? ToriRSServer_NpcInfo(type)->name : name,
                type);
            return TORIRSSERVER_TRIGGER_RAN;
        }

        if( ToriRSServer_WorldNpcTypeIsPassive(srv, type) )
        {
            /* Already held. RAN and not FAILED: a setup line that names the
             * same type twice has got what it asked for, and a test whose
             * cheats are generated should not have to know whether an earlier
             * one covered this. */
            say(srv, "%s (%d) is already passive.",
                ToriRSServer_NpcInfoKnown(type) ? ToriRSServer_NpcInfo(type)->name : name,
                type);
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( srv->passive_npc_type_count >= TORIRSSERVER_PASSIVE_NPC_TYPES_MAX )
        {
            say(srv, "::passive: already holding %d types; ::passive off first.",
                TORIRSSERVER_PASSIVE_NPC_TYPES_MAX);
            return TORIRSSERVER_TRIGGER_FAILED;
        }

        srv->passive_npc_types[srv->passive_npc_type_count] = type;
        srv->passive_npc_type_count++;
        broken = cheat_passive_break_off(srv, type);
        say(srv, "%s (%d) is passive (%d fight(s) broken off).",
            ToriRSServer_NpcInfoKnown(type) ? ToriRSServer_NpcInfo(type)->name : name,
            type, broken);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "talk", 4) == 0 )
    {
        /*
         * `::talk <slot|name> [op]` fires [opnpc<op>] on an npc without needing
         * a right-click, so every trigger is drivable from a headless session.
         *
         * The name form is what makes it usable: the roster is built from the
         * map squares in whatever order the walk finds them, so a slot number is
         * a different npc between runs and after any content change. `::talk
         * hans 1` means the same thing every time.
         */
        int slot = -1;
        int op_num = 1;
        char name[64] = { 0 };

        if( sscanf(text, "talk %63s %d", name, &op_num) >= 1 && name[0] &&
            !(name[0] >= '0' && name[0] <= '9') )
        {
            int type = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_NPC, name);

            for( int i = 0; i < TORIRSSERVER_NPC_MAX && slot < 0; i++ )
            {
                if( srv->npcs[i].active && srv->npcs[i].type == type )
                    slot = i;
            }
            if( slot < 0 )
            {
                say(srv, "No `%s` in the world.", name);
                return TORIRSSERVER_TRIGGER_RAN;
            }
            say(srv, "Talking to %s (slot %d).", ToriRSServer_NpcInfo(srv->npcs[slot].type)->name, slot);
        }
        else
        {
            slot = 0;
            (void)sscanf(text, "talk %d %d", &slot, &op_num);
        }
        if( op_num < 1 || op_num > 5 )
            op_num = 1;
        if( slot >= 0 && slot < TORIRSSERVER_NPC_MAX && srv->npcs[slot].active )
        {
            /* `::talk` is a diagnostic, so it reports both misses distinctly:
             * nothing bound, versus a script that was bound and blew up. Not a
             * fallback — it is the cheat telling its user what happened. */
            switch( ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_OPNPC1 + (op_num - 1),
                                                srv->npcs[slot].type, -1, slot) )
            {
            case TORIRSSERVER_TRIGGER_NONE:
                say(srv, "npc %d has no [opnpc%d] script.", srv->npcs[slot].type, op_num);
                break;
            case TORIRSSERVER_TRIGGER_FAILED:
                say(srv, "npc %d's [opnpc%d] script failed — see the log.",
                    srv->npcs[slot].type, op_num);
                break;
            default:
                break;
            }
        }
        return TORIRSSERVER_TRIGGER_RAN;
    }

    /* `::equip <slot>` was here and calling `equip_from_slot`. It is
     * `[debugproc,equip]` in general/scripts/misc/cheat_equip.rs2 now — it went
     * with `equip_from_slot`, being one of its four callers, and the cheat
     * handler was already offering the line to a debugproc first, so this
     * branch had been unreachable since that file landed. */

    if( strncmp(text, "setting ", 8) == 0 )
    {
        /*
         * `::setting <varbit> <value>` -- a staff tool: the write an All
         * Settings row makes, typed. It goes through the same door as the
         * panel's own (ToriRSServer_SettingsVarWrite, fed by the client's
         * TORIRS_CONTROL_SETTINGS_VAR), so it can set exactly what a player's
         * panel can and nothing more; `::setvar` is the unchecked one.
         */
        int varbit_id = -1;
        int value = 0;

        if( sscanf(text, "setting %d %d", &varbit_id, &value) != 2 )
        {
            say(srv, "setting: expected ::setting <varbit> <value>.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( ToriRSServer_SettingsVarWrite(srv, srv->active_player, TORIRS_CONTROL_SETTINGS_VARBIT,
                                          varbit_id, value) != TORIRSSERVER_SETTINGS_APPLIED )
            say(srv, "setting: varbit %d = %d is not a write any All Settings row makes.",
                varbit_id, value);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "minimap ", 8) == 0 )
    {
        int state = -1;
        if( sscanf(text, "minimap %d", &state) != 1 || state < 0 || state > 5 )
        { say(srv, "minimap: expected state 0..5."); return TORIRSSERVER_TRIGGER_RAN; }
        ToriRSServer_SendMinimapToggle(srv->active_player, state);
        fprintf(stderr, "minimap: requested native state=%d\n", state);
        return TORIRSSERVER_TRIGGER_RAN;
    }
    if( strncmp(text, "ifhide ", 7) == 0 )
    {
        int uid = -1, hidden = -1;
        if( sscanf(text, "ifhide %i %d", &uid, &hidden) != 2 || uid < 0 || (hidden != 0 && hidden != 1) )
        { say(srv, "ifhide: expected component uid and 0 or 1."); return TORIRSSERVER_TRIGGER_RAN; }
        ToriRSServer_SendIfSethide(srv->active_player, uid, hidden);
        fprintf(stderr, "ifhide: requested native component=(%d|%d) hidden=%d\n", uid >> 16, uid & 65535, hidden);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "layout ", 7) == 0 )
    {
        /*
         * `::layout <0|1|2>` — Fixed / Resizable Classic / Resizable Modern,
         * mid-session, through the same door the All Settings Display row uses.
         *
         * The headless client can drive a resize and a tab switch already
         * (TORIRS_SIM_RESIZE, TORIRS_SIM_CLICK_AT) but had no way at all to
         * make the server swap the TOPLEVEL under a running session -- the one
         * event a gameframe plugin has to survive and the only one no harness
         * could reach. Opening the All Settings panel and hitting the row by
         * pixel is a dozen clicks that break whenever the panel moves.
         *
         * The synthesized IF_BUTTON and not a direct field write, because the
         * field is only half of it: `handle_if_button_op` latches the choice,
         * clears the older dropdown latch, synchronizes the arrangement varbit
         * and lets the echoed clientscript's WINDOW_STATUS through in the right
         * order. A cheat that set `client_layout_mode` itself would test a path
         * no player can take. @see the layout block in
         * torirs_server_world_selftest.c, which builds the same payload.
         */
        int mode = -1;
        int layout_buttons;
        uint8_t button[6];
        struct RsprotBuf out;

        if( sscanf(text, "layout %d", &mode) != 1 || mode < 0 || mode > 2 )
        {
            say(srv, "layout: expected ::layout <0 fixed|1 classic|2 modern>.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        layout_buttons = ToriRSServer_ContentSymbol(
            TORIRSSERVER_PACK_COMPONENT,
            "settings_side:display_dynamic_setting_1_buttons");
        if( layout_buttons <= 0 )
        {
            say(srv, "layout: this cache has no Display row to press.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        rsprot_buf_wrap(&out, button, sizeof(button));
        rsprot_p4_1234(&out, layout_buttons);
        rsprot_p2_12(&out, mode + 1);
        handle_if_button_op(
            srv, PKTOUT_NAME_IF_BUTTON1, button, (int)out.wpos);
        fprintf(stderr, "layout: pressed Display row sub %d\n", mode + 1);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "style", 5) == 0 )
    {
        /*
         * `::style <0-3>` sets the attack style.
         *
         * The combat tab is the real way in, and it is not wired: at rev 230
         * the style lives in varp 43, which the tab's CS2 writes on a button
         * click — and the mock has no server-side handler for that interface's
         * buttons. Rather than pretend, the style is settable here and the varp
         * is mirrored so the tab renders the right selection.
         */
        int style = 0;

        (void)sscanf(text, "style %d", &style);
        if( style < 0 || style > 3 )
            style = 0;
        ToriRSServer_WorldSetAttackStyle(srv, style);
        say(srv, "Attack style: %s.",
            style == TORIRSSERVER_STYLE_ACCURATE      ? "accurate"
            : style == TORIRSSERVER_STYLE_AGGRESSIVE  ? "aggressive"
            : style == TORIRSSERVER_STYLE_DEFENSIVE   ? "defensive"
                                                 : "controlled");
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "setlevel", 8) == 0 )
    {
        /* `::setlevel <stat> <level>` — accept either the pack name (`magic`,
         * `summoning`) or the diagnostic numeric id.  Resolving through the
         * stat pack keeps game-facing names and ids out of this engine seam.
         * XP is set to the threshold for that level so base survives logout
         * (LostCity setLevel). */
        /*
         * A refusal is TRIGGER_FAILED with a message, as `::setvar`'s are.
         * Before, a misspelt stat (`strenght`), a level outside 1..99 or a
         * missing level set nothing, said nothing and answered RAN, so a
         * `t.cheat("::setlevel ...")` inside a quest's run() reported ok and
         * the fight that followed ran at level 1 (seam19 made only the setup
         * loop read the stat back; this makes every caller hear it).
         */
        char stat_arg[64] = { 0 };
        int stat = -1;
        int level = 0;
        char* end = NULL;
        long numeric;

        if( sscanf(text, "setlevel %63s %d", stat_arg, &level) != 2 )
        {
            say(srv, "Usage: ::setlevel <stat> <level 1-99>");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        numeric = strtol(stat_arg, &end, 10);
        if( end && end != stat_arg && *end == '\0' )
            stat = (int)numeric;
        else
            stat = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_STAT, stat_arg);
        if( stat < 0 || stat >= TORIRSSERVER_STAT_COUNT )
        {
            say(srv, "::setlevel: no stat is named '%s'.", stat_arg);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( level < 1 || level > 99 )
        {
            say(srv, "::setlevel: level %d is outside 1-99.", level);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        ToriRSServer_CombatSetLevel(player, stat, level);
        say(srv, "Set stat %d to %d.", stat, level);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "wield ", 6) == 0 )
    {
        /*
         * `::wield <item_name|objid>` — harness shortcut: find the obj in the
         * backpack and run the SAME synthesized-OPHELD path an inventory Wield
         * click takes, so equip requirements, the two-handed swap and the worn
         * mirror all behave exactly as a real click. Exists because a capture
         * harness cannot reliably aim a pixel click at whichever inventory
         * cell the item landed in.
         *
         * The argument is resolved exactly like `::give`'s
         * (cheat_obj_from_name: a gameval symbol, a display name, or a bare
         * number). Seam pass 29 (setup_wield_text_read_and_reach_honesty):
         * arthur's setup said `::wield rune_scimitar`, this branch took only
         * a number, printed its Usage line and returned RAN -- so the setup
         * loop heard `ok` and the quest fought its boss unarmed. Every miss
         * now returns FAILED (t.cheat -> refused), and the sentence names
         * what was wrong. The wield itself is still content's to refuse
         * (`~equip`'s level check); whether the item ended up WORN is the
         * caller's reading (run.py's setup loop reads the worn container).
         */
        char arg[64] = { 0 };
        char suggest[256] = { 0 };
        int obj_id = -1;
        int slot = -1;

        if( sscanf(text, "wield %63s", arg) != 1 )
        {
            say(srv, "Usage: ::wield <item_name|objid> (must be in the backpack)");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        obj_id = cheat_obj_from_name(arg, suggest, sizeof(suggest));
        if( obj_id < 0 )
        {
            if( suggest[0] )
                say(srv, "::wield: which %s? %s", arg, suggest);
            else
                say(srv, "::wield: no item named '%s'.", arg);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
            if( player->inv[i].obj_id == obj_id )
            {
                slot = i;
                break;
            }
        if( slot < 0 )
        {
            say(srv, "::wield: no %s (%d) in the backpack.", arg, obj_id);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        {
            uint8_t held[10];
            struct RsprotBuf out;

            rsprot_buf_wrap(&out, held, sizeof(held));
            wire_in_held(&out, obj_id, slot, ToriRSServer_Ids()->com_inventory_items);
            handle_opheld(srv, 2, held, (int)out.wpos);
        }
        /* "Sent", not "Wielded": content may refuse it (level, quest). */
        say(srv, "::wield: sent Wield for %s (%d) from slot %d.", arg, obj_id, slot);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strcmp(text, "welcome") == 0 )
    {
        /* `::welcome`: this account's next login shows the welcome screen,
         * which a content test's logins skip (login_shows_welcome) -- so a
         * test reaches it through the real login burst, relogging after this.
         * Not a mid-session open: Jagex never switches a session back onto
         * toplevel_display, and the client is only ever asked to build it as
         * a login's first root. */
        snprintf(srv->welcome_next_login, sizeof(srv->welcome_next_login), "%s", player->account_name);
        say(srv, "Your next login shows the welcome screen.");
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "equipstats", 10) == 0 )
    {
        /* `::equipstats` opens the bonus screen without walking the sidebar —
         * "View equipment stats" is two clicks deep on the worn tab. */
        ToriRSServer_EquipmentOpenStats(srv);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "run", 3) == 0 )
    {
        /* `::run [0|1]` — the run toggle without a keyboard. The client sets
         * it with ctrl held on a move request, which the headless harness has
         * no way to synthesise. */
        int want = !player->run_toggle;
        (void)sscanf(text, "run %d", &want);
        player->run_toggle = want != 0;
        ToriRSServer_WorldSetVarp(srv, ToriRSServer_WorldVarp("varp_option_run"), player->run_toggle);
        say(srv, "Run %s (%d%%).", player->run_toggle ? "on" : "off",
            player->run_energy * 100 / TORIRSSERVER_RUN_ENERGY_MAX);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "god", 3) == 0 )
    {
        /* `::god [0|1]` — debug invulnerability, gated in the one player damage
         * funnel (ToriRSServer_CombatHitPlayer) and against hitpoint drains from
         * the stat opcodes (godmode_blocks_stat_write). Its reason for existing
         * is measurement: profiling a live encounter means standing in it and
         * moving around, and without this the death sequence teleports the
         * player out and rebuilds the scene partway through every run, which
         * shows up in a frame-time trace as work that has nothing to do with
         * what was being measured. */
        int want = !player->godmode;
        (void)sscanf(text, "god %d", &want);
        player->godmode = want != 0;
        /* Top up on the way in, so a run does not start on a sliver of health
         * left over from before the flag was set. The stat update carries the
         * new value; no damage mask, because no hit was queued -- the mask
         * alone made the encoder send the player's last splat again from the
         * stale `damage` / `damage_type` mirrors. */
        if( player->godmode )
        {
            player->hitpoints = player->max_hitpoints;
            ToriRSServer_CombatSyncHitpoints(player);
        }
        say(srv, "God mode %s.", player->godmode ? "on" : "off");
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "bank", 4) == 0 )
    {
        /* `::bank` opens the bank without walking to a booth — the Lumbridge
         * ones are on the castle's top floor, two staircases from the spawn
         * tile, which is a long way to go to check a packet. */
        ToriRSServer_BankOpen(srv);
        ToriRSServer_ScriptsEngineMounted(player, ToriRSServer_Ids()->iface_bankmain);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "fight", 5) == 0 )
    {
        /*
         * `::fight [slot]` engages an npc without needing a right-click, so
         * combat is drivable from a headless session.
         *
         * With no slot it picks the nearest attackable one. A bare slot number
         * is a poor harness argument: the roster is built from the map squares
         * in whatever order the walk finds them, so slot 0 is wherever it
         * happens to be — usually across Lumbridge, sometimes a shopkeeper.
         * "The thing in front of me" is what a headless run actually means.
         */
        int slot = -1;

        if( sscanf(text, "fight %d", &slot) != 1 )
        {
            int best = -1;

            for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
            {
                struct ToriRSServerNpc* npc = &srv->npcs[i];
                int dx;
                int dz;
                int distance;

                if( !npc->active || npc->death_tick >= 0 || npc->level != player->level )
                    continue;
                if( !ToriRSServer_CombatAttackable(npc->type) )
                    continue;
                dx = npc->x > player->x ? npc->x - player->x : player->x - npc->x;
                dz = npc->z > player->z ? npc->z - player->z : player->z - npc->z;
                distance = dx > dz ? dx : dz;
                if( best < 0 || distance < best )
                {
                    best = distance;
                    slot = i;
                }
            }
            if( slot < 0 )
            {
                say(srv, "No attackable npc in the world.");
                return TORIRSSERVER_TRIGGER_RAN;
            }
            say(srv, "Attacking %s (slot %d, %d tiles).", ToriRSServer_NpcInfo(srv->npcs[slot].type)->name,
                slot, best);
        }
        ToriRSServer_CombatEngage(srv, slot);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "useon", 5) == 0 )
    {
        /*
         * `::useon <a> <b>` — "use A on B", where B is the one clicked second,
         * the way the OPHELDU body orders them.
         *
         * The only other way to reach the four-rung resolver is a real client
         * with both items in the backpack, which is why the resolver could
         * swallow a whole family of pairs unnoticed: every skill selftest calls
         * its recipe `~proc` directly and never dispatches at all. Both items
         * are given first if absent, because "did this pair dispatch" is the
         * question and "do I happen to be holding them" is not.
         *
         * Reversing the arguments is a different test, not the same one — rung 2
         * is what makes one binding answer either order, so a pair that works one
         * way round and not the other is the interesting result. Run it both ways.
         */
        char arg_a[64] = { 0 };
        char arg_b[64] = { 0 };
        char suggest[256] = { 0 };
        int a;
        int b;
        int slot_a = -1;
        int slot_b = -1;
        struct ToriRSServerContainer* row;

        if( sscanf(text, "useon %63s %63s", arg_a, arg_b) != 2 )
        {
            say(srv, "Usage: ::useon <item_a> <item_b>   (b is the one clicked second)");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        a = cheat_obj_from_name(arg_a, suggest, sizeof(suggest));
        if( a < 0 )
        {
            if( suggest[0] )
                say(srv, "Which %s? %s", arg_a, suggest);
            else
                say(srv, "No item named '%s'.", arg_a);
            return TORIRSSERVER_TRIGGER_RAN;
        }
        suggest[0] = '\0';
        b = cheat_obj_from_name(arg_b, suggest, sizeof(suggest));
        if( b < 0 )
        {
            if( suggest[0] )
                say(srv, "Which %s? %s", arg_b, suggest);
            else
                say(srv, "No item named '%s'.", arg_b);
            return TORIRSSERVER_TRIGGER_RAN;
        }

        row = ToriRSServer_ContainerResolve(srv, player, ToriRSServer_Ids()->inv_backpack);
        if( !row )
        {
            say(srv, "No backpack container.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
        {
            if( player->inv[i].obj_id == a && slot_a < 0 )
                slot_a = i;
            else if( player->inv[i].obj_id == b && slot_b < 0 )
                slot_b = i;
        }
        if( slot_a < 0 || slot_b < 0 )
        {
            if( slot_a < 0 )
                ToriRSServer_ContainerAdd(row, a, 1, 0);
            if( slot_b < 0 )
                ToriRSServer_ContainerAdd(row, b, 1, 0);
            slot_a = slot_b = -1;
            for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
            {
                if( player->inv[i].obj_id == a && slot_a < 0 )
                    slot_a = i;
                else if( player->inv[i].obj_id == b && slot_b < 0 )
                    slot_b = i;
            }
        }
        if( slot_a < 0 || slot_b < 0 )
        {
            say(srv, "No room to hold both items.");
            return TORIRSSERVER_TRIGGER_RAN;
        }

        {
            uint8_t body[20];
            struct RsprotBuf out;

            rsprot_buf_wrap(&out, body, sizeof(body));
            wire_in_held_on_held(&out, b, slot_b, 0, a, slot_a, 0);
            fprintf(stderr, "torirsserver: ::useon %s(%d,slot %d) on %s(%d,slot %d)\n", arg_a, a,
                    slot_a, arg_b, b, slot_b);
            ToriRSServer_WorldHandle(player, PKTOUT_NAME_OPHELDU, body, (int)out.wpos);
        }
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "blowpipe", 8) == 0 && (text[8] == '\0' || text[8] == ' ') )
    {
        /*
         * `::blowpipe <dart> <count> <scales>` -- a LOADED toxic blowpipe in
         * the backpack, as one bring-along line beside `::give` (raid seam33,
         * kit_loaded_blowpipe). `::blowpipe` alone reads the load back.
         *
         * Why a cheat at all: `::give toxic_blowpipe_loaded` hands a pipe with
         * nothing in it. The load lives on the item instance (item vars keyed
         * by the dart's own obj id and by `snakeboss_scale`, content's
         * blowpipe_ammo.rs2 header), and a setup list is cheat strings only, so
         * before this a raider's blowpipe was five ticks of use-on clicks in
         * every harness's run() plus a backpack slot juggled for the scales
         * (_play_nylocas.lua, the Normal ranger).
         *
         * HOW IT LOADS: exactly the way a player does. The three items are
         * given (the same ToriRSServer_ContainerAdd `::give` uses), then the
         * content's own `[opheldu,toxic_blowpipe]` is dispatched twice through
         * handle_opheldu -- the packet a "Use dart -> pipe" click sends --
         * darts first, then the scales onto the now-loaded pipe
         * (~blowpipe_fill_darts, ~blowpipe_fill_scales). Nothing here writes an
         * item var, knows which objs are darts, or knows the 16,383 cap: the
         * content decides all of that, and the cheat reads the slot back and
         * answers FAILED unless the pipe holds exactly what was asked and the
         * darts and scales left the backpack. The cap pre-check reads the
         * content's own ^blowpipe_max_darts / ^blowpipe_max_scales.
         *
         * Refused (FAILED, t.cheat -> refused, so a setup line stops the run)
         * when the backpack already holds a toxic blowpipe, that dart or
         * Zulrah's scales -- the content's fill would load THOSE too and the
         * count would not be the one asked -- or has too few free slots for
         * the three stacks before they collapse into the one pipe.
         *
         * The readout, `::blowpipe` with no argument, is read-only: the worn
         * weapon slot first, then the first backpack slot holding a toxic
         * blowpipe, printed as one key=value line the driver parses
         * (state.lua t.inv.blowpipe):
         *   blowpipe where=worn pipe=<obj> dart=<obj|-1> darts=<n> scales=<n>
         */
        int pipe_empty = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_OBJ, "toxic_blowpipe");
        int pipe_loaded = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_OBJ, "toxic_blowpipe_loaded");
        int scale_obj = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_OBJ, "snakeboss_scale");
        char dart_arg[64] = { 0 };
        char suggest[256] = { 0 };
        int dart_obj = -1;
        int darts = 0;
        int scales = 0;
        int max_darts = 0;
        int max_scales = 0;
        int free_slots = 0;
        int need_slots;
        int pipe_slot = -1;
        int use_slot = -1;
        int loaded_darts;
        int loaded_scales;
        int left_darts = 0;
        int left_scales = 0;
        struct ToriRSServerContainer* backpack;

        if( pipe_empty < 0 || pipe_loaded < 0 || scale_obj < 0 )
        {
            say(srv, "::blowpipe: this content has no toxic_blowpipe / toxic_blowpipe_loaded /"
                     " snakeboss_scale obj.");
            return TORIRSSERVER_TRIGGER_FAILED;
        }

        if( text[8] == '\0' )
        {
            const struct ToriRSServerItem* item = NULL;
            const char* where = "worn";
            int read_dart = -1;
            int read_darts = 0;

            if( player->worn[TORIRSSERVER_WEAR_WEAPON].obj_id == pipe_loaded ||
                player->worn[TORIRSSERVER_WEAR_WEAPON].obj_id == pipe_empty )
                item = &player->worn[TORIRSSERVER_WEAR_WEAPON];
            for( int i = 0; !item && i < TORIRSSERVER_INV_SLOTS; i++ )
                if( player->inv[i].obj_id == pipe_loaded || player->inv[i].obj_id == pipe_empty )
                {
                    item = &player->inv[i];
                    where = "inv";
                }
            if( !item )
            {
                say(srv, "::blowpipe: no toxic blowpipe worn or in the backpack.");
                return TORIRSSERVER_TRIGGER_FAILED;
            }
            /* The dart is whichever non-scale key the content keyed: one
             * holding darts first, else a drained one (a drain leaves 0). */
            for( int i = 0; i < TORIRSSERVER_ITEM_VAR_MAX; i++ )
            {
                if( item->var_key[i] < 0 || item->var_key[i] == scale_obj )
                    continue;
                if( read_dart < 0 || (read_darts <= 0 && item->var_val[i] > 0) )
                {
                    read_dart = item->var_key[i];
                    read_darts = item->var_val[i];
                }
            }
            say(srv, "blowpipe where=%s pipe=%d dart=%d darts=%d scales=%d", where, item->obj_id,
                read_dart, read_darts, ToriRSServer_ItemGetVar(item, scale_obj));
            return TORIRSSERVER_TRIGGER_RAN;
        }

        if( sscanf(text, "blowpipe %63s %d %d", dart_arg, &darts, &scales) != 3 )
        {
            say(srv, "Usage: ::blowpipe <dart_name> <dart_count> <scale_count>   (::blowpipe alone"
                     " reads the load)");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        dart_obj = cheat_obj_from_name(dart_arg, suggest, sizeof(suggest));
        if( dart_obj < 0 )
        {
            if( suggest[0] )
                say(srv, "::blowpipe: which %s? %s", dart_arg, suggest);
            else
                say(srv, "::blowpipe: no item named '%s'.", dart_arg);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( !cheat_var_value_from_text("^blowpipe_max_darts", &max_darts) ||
            !cheat_var_value_from_text("^blowpipe_max_scales", &max_scales) )
        {
            say(srv, "::blowpipe: no ^blowpipe_max_darts / ^blowpipe_max_scales constant.");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( darts < 1 || darts > max_darts || scales < 0 || scales > max_scales )
        {
            say(srv, "::blowpipe: %d darts and %d scales; the pipe holds 1..%d darts and 0..%d"
                     " scales (blowpipe_ammo.constant).",
                darts, scales, max_darts, max_scales);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
        {
            int held = player->inv[i].obj_id;

            if( held < 0 )
            {
                free_slots++;
                continue;
            }
            if( held == pipe_empty || held == pipe_loaded || held == dart_obj ||
                held == scale_obj )
            {
                say(srv, "::blowpipe: the backpack already holds %s (slot %d); the load would"
                         " take it too.",
                    ToriRSServer_ObjInfo(held)->name, i);
                return TORIRSSERVER_TRIGGER_FAILED;
            }
        }
        need_slots = scales > 0 ? 3 : 2;
        if( free_slots < need_slots )
        {
            say(srv, "::blowpipe: %d free backpack slot(s); loading needs %d (put it early in"
                     " the kit).",
                free_slots, need_slots);
            return TORIRSSERVER_TRIGGER_FAILED;
        }

        backpack = ToriRSServer_ContainerResolve(srv, player, ToriRSServer_Ids()->inv_backpack);
        if( !backpack )
        {
            say(srv, "No backpack container.");
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        if( ToriRSServer_ContainerAdd(backpack, pipe_empty, 1, 0) != 1 ||
            ToriRSServer_ContainerAdd(backpack, dart_obj, darts, 0) != darts ||
            (scales > 0 && ToriRSServer_ContainerAdd(backpack, scale_obj, scales, 0) != scales) )
        {
            say(srv, "::blowpipe: the pipe, %d x %s and %d scales did not all fit (is %s a"
                     " stackable dart?).",
                darts, dart_arg, scales, dart_arg);
            return TORIRSSERVER_TRIGGER_FAILED;
        }

        /* Use the darts on the pipe, then the scales on the loaded pipe: the
         * body ::useon builds -- the clicked-second item (the pipe) first, the
         * used item second. */
        for( int step = 0; step < (scales > 0 ? 2 : 1); step++ )
        {
            int pipe_now = step == 0 ? pipe_empty : pipe_loaded;
            int use_obj = step == 0 ? dart_obj : scale_obj;
            uint8_t body[20];
            struct RsprotBuf out;

            pipe_slot = -1;
            use_slot = -1;
            for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
            {
                if( player->inv[i].obj_id == pipe_now && pipe_slot < 0 )
                    pipe_slot = i;
                if( player->inv[i].obj_id == use_obj && use_slot < 0 )
                    use_slot = i;
            }
            if( pipe_slot < 0 || use_slot < 0 )
            {
                say(srv, "::blowpipe: step %d found no %s or no %s in the backpack; the content"
                         " did not load the darts.",
                    step + 1, ToriRSServer_ObjInfo(pipe_now)->name,
                    ToriRSServer_ObjInfo(use_obj)->name);
                return TORIRSSERVER_TRIGGER_FAILED;
            }
            rsprot_buf_wrap(&out, body, sizeof(body));
            wire_in_held_on_held(&out, pipe_now, pipe_slot, ToriRSServer_Ids()->com_inventory_items,
                                 use_obj, use_slot, ToriRSServer_Ids()->com_inventory_items);
            handle_opheldu(srv, body, (int)out.wpos);
        }

        pipe_slot = -1;
        for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
        {
            if( player->inv[i].obj_id == pipe_loaded && pipe_slot < 0 )
                pipe_slot = i;
            if( player->inv[i].obj_id == dart_obj )
                left_darts += player->inv[i].count;
            if( player->inv[i].obj_id == scale_obj )
                left_scales += player->inv[i].count;
        }
        loaded_darts = pipe_slot >= 0 ? ToriRSServer_ItemGetVar(&player->inv[pipe_slot], dart_obj) : 0;
        loaded_scales =
            pipe_slot >= 0 ? ToriRSServer_ItemGetVar(&player->inv[pipe_slot], scale_obj) : 0;
        if( pipe_slot < 0 || loaded_darts != darts || loaded_scales != scales || left_darts != 0 ||
            left_scales != 0 )
        {
            say(srv, "::blowpipe: asked %d x %s and %d scales; the content loaded %d and %d (pipe"
                     " slot %d), %d darts and %d scales still in the backpack.",
                darts, dart_arg, scales, loaded_darts, loaded_scales, pipe_slot, left_darts,
                left_scales);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        say(srv, "::blowpipe: loaded %s (slot %d) with %d x %s and %d Zulrah's scales.",
            ToriRSServer_ObjInfo(pipe_loaded)->name, pipe_slot, darts,
            ToriRSServer_ObjInfo(dart_obj)->name, scales);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "give", 4) == 0 )
    {
        /*
         * `::give <name> [count]` — any item in the game, by the name a player
         * would say it out loud, underscored: `::give scythe_of_vitur`,
         * `::give coins 100000`, `::give rune_platebody 2`.
         *
         * `::item` is the same act keyed on a number, and a number is not
         * something anyone has: an obj id has to be looked up in a table before
         * it can be typed, which is the step this removes. It stays because a
         * harness that already knows the id should not be made to spell it.
         *
         * The add goes through `ToriRSServer_ContainerAdd` — the same
         * `Inventory.add` the `inv_add` opcode uses — so a stackable merges
         * onto the stack already held, an unstackable takes one slot per unit,
         * and the backpack's listener sends an UPDATE_INV without this branch
         * knowing a packet exists. The one-at-a-time loop this used to need (the
         * shared add put a whole count in one slot) went with that gap.
         */
        char arg[64] = { 0 };
        char suggest[256] = { 0 };
        int want = 1;
        int given = 0;
        struct ToriRSServerContainer* row;
        const struct ToriRSServerObjInfo* info;

        if( sscanf(text, "give %63s %d", arg, &want) < 1 )
        {
            say(srv, "Usage: ::give <item_name> [count]");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( want < 1 )
            want = 1;

        obj_id = cheat_obj_from_name(arg, suggest, sizeof(suggest));
        if( obj_id < 0 )
        {
            if( suggest[0] )
                say(srv, "Which %s? %s", arg, suggest);
            else
                say(srv, "No item named '%s'.", arg);
            return TORIRSSERVER_TRIGGER_RAN;
        }
        info = ToriRSServer_ObjInfo(obj_id);
        if( !info->known )
        {
            say(srv, "Obj %d ('%s') has no record in this cache.", obj_id, arg);
            return TORIRSSERVER_TRIGGER_RAN;
        }

        row = ToriRSServer_ContainerResolve(srv, player, ToriRSServer_Ids()->inv_backpack);
        if( !row )
        {
            say(srv, "No backpack container.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        given = ToriRSServer_ContainerAdd(row, obj_id, want, 0);
        if( given <= 0 )
            say(srv, "No room for %s.", info->name);
        else if( given < want )
            say(srv, "Gave %d x %s (%d), %d did not fit.", given, info->name, obj_id,
                want - given);
        else
            say(srv, "Gave %d x %s (%d).", given, info->name, obj_id);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "charge ", 7) == 0 )
    {
        /*
         * `::charge <item_name> <count>` -- the charges an item carries, set
         * outright: `::charge abyssal_tentacle 10000`.
         *
         * A charged item's count lives on the item instance, an item var keyed
         * by its own obj id (`inv_setvar`; charges_item_var.rs2), and `::give`
         * hands it over with none, so a given abyssal tentacle reverts to the
         * kraken tentacle on its first hit (abyssal_tentacle.rs2
         * `~abyssal_tentacle_drain`). This writes the same var `~charges_item_set`
         * writes -- worn first, where a kit wields its weapon, then the backpack
         * -- the way `::tobkit` charges its scythe.
         */
        char arg[64] = { 0 };
        char suggest[256] = { 0 };
        int want = 0;
        int charge_obj;
        const struct ToriRSServerIds* ids = ToriRSServer_Ids();
        int const where[2] = { ids->inv_worn, ids->inv_backpack };

        if( sscanf(text, "charge %63s %d", arg, &want) < 2 || want < 0 )
        {
            say(srv, "Usage: ::charge <item_name> <count>");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        charge_obj = cheat_obj_from_name(arg, suggest, sizeof(suggest));
        if( charge_obj < 0 )
        {
            if( suggest[0] )
                say(srv, "Which %s? %s", arg, suggest);
            else
                say(srv, "No item named '%s'.", arg);
            return TORIRSSERVER_TRIGGER_RAN;
        }
        for( int w = 0; w < 2; w++ )
        {
            struct ToriRSServerContainer* row = ToriRSServer_ContainerResolve(srv, player, where[w]);
            if( !row )
                continue;
            for( int slot = 0; slot < row->slots; slot++ )
            {
                if( row->items[slot].obj_id != charge_obj )
                    continue;
                ToriRSServer_ItemSetVar(&row->items[slot], charge_obj, want);
                ToriRSServer_ContainerMark(row, slot);
                say(srv, "%s (%d) holds %d charge(s).", ToriRSServer_ObjInfo(charge_obj)->name, charge_obj, want);
                return TORIRSSERVER_TRIGGER_RAN;
            }
        }
        say(srv, "You are not wearing or carrying %s.", arg);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strcmp(text, "coxolmsolo") == 0 || strcmp(text, "olmpractice") == 0 )
    {
        /*
         * `::coxolmsolo` / `::olmpractice` (the same kit under the name a
         * player practising the Olm asks for) -- the start of the Olm solo solver, by hand: the
         * stats, prayer unlocks, varps, worn kit and backpack of
         * test/raids/cox_olm_solo.lua's setup, then `::coxolmrush` to the
         * tile outside the barrier. Step through it (or `::coxolm`) to wake
         * the Olm.
         *
         * The kit is that test's setup list, line for line, each line
         * dispatched exactly as the packet would dispatch it (content first,
         * then this ladder) -- not a second implementation of what `::wield`,
         * `::blowpipe` or `::setlevel` do. Keep the two lists the same: a
         * change to the solver's kit is a change here.
         *
         * Prefixed by a bare `::resetcharacter` (reset_character_clean: any
         * raid left, backpack and worn emptied, effects and boosts cleared,
         * stats restored) so a live character starts from what the test's
         * fresh account does. NOT `::resetcharacter fixture fresh_lumbridge`:
         * that zeroes every perm varp and empties the bank. Run it first by
         * hand for the test's exact account.
         *
         * Stops at the first line that did not land: a refusal, an unknown
         * command, a wield content declined (the cheat answers "sent"), or a
         * raid that did not start.
         */
        static const char* const kit[] = {
            "resetcharacter",
            "clearinv",
            "setlevel attack 99", "setlevel strength 99", "setlevel defence 99",
            "setlevel hitpoints 99", "setlevel prayer 99", "setlevel magic 99",
            "setlevel ranged 99", "setlevel agility 99",
            "setvar varbit_kr_quest ^kr_complete",
            "setvar varbit_kr_knightwaves_state 8",
            "setvar varbit_prayer_rigour_unlocked 1",
            "setvar varbit_prayer_augury_unlocked 1",
            "setvar varbit_prayer_preserve_unlocked 1",
            "setvar varp8023_barbarian_vial_smash 1",
            "give fris_kingly_helm 1", "wield fris_kingly_helm",
            "give barbassault_penance_fighter_torso 1", "wield barbassault_penance_fighter_torso",
            "give black_dragonhide_chaps 1", "wield black_dragonhide_chaps",
            "give hundred_gauntlets_level_10 1", "wield hundred_gauntlets_level_10",
            "give abyssal_tentacle 1", "wield abyssal_tentacle",
            "give dragon_parryingdagger 1", "wield dragon_parryingdagger",
            "give enchanted_onyx_amulet 1", "wield enchanted_onyx_amulet",
            "give tzhaar_cape_fire 1", "wield tzhaar_cape_fire",
            "give dragon_boots 1", "wield dragon_boots",
            "give nzone_berzerker_ring 1", "wield nzone_berzerker_ring",
            "charge abyssal_tentacle 10000",
            "give dragon_bolts_enchanted_ruby 300", "wield dragon_bolts_enchanted_ruby",
            "clearinv",
            "blowpipe dragon_dart 2000 2000",
            "give avas_assembler 1",
            "give toxic_tots_charged 1", "charge toxic_tots_charged 2500",
            "give occult_necklace 1", "give ma2_saradomin_cape 1",
            "give xbows_crossbow_dragon 1", "give black_dragonhide_body 1",
            "give mystic_robe_top 1", "give mystic_robe_bottom 1",
            "give bgs 1",
            "give raids_vial_overload_strong_4 2", "give raids_vial_xericaid_strong_4 6",
            "give raids_vial_revitalisation_strong_4 4", "give raids_vial_prayer_strong_4 4",
            "give 4dosestamina 1",
            "give bh_rune_pouch 1",
            "setvar varbit_rune_pouch_type_1 1", "setvar varbit_rune_pouch_quantity_1 500",
            "setvar varbit_rune_pouch_type_2 2", "setvar varbit_rune_pouch_quantity_2 500",
            "setvar varbit_rune_pouch_type_3 5", "setvar varbit_rune_pouch_quantity_3 500",
            "coxolmrush",
        };
        int cox_active = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP, "varp_torirs_cox_active");

        if( cox_active < 0 )
        {
            say(srv, "::%s: this content has no varp_torirs_cox_active.", text);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        assert(ToriRSServer_VarpSlot(cox_active) >= 0);
        if( cheat_run_kit(srv, player, text, kit, sizeof(kit) / sizeof(kit[0])) !=
            TORIRSSERVER_TRIGGER_RAN )
            return TORIRSSERVER_TRIGGER_FAILED;
        if( ToriRSServer_Varp(player, cox_active) == 0 )
        {
            say(srv, "::%s: kit on, but no raid started; still where you were.", text);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        say(srv, "::%s: Olm solo kit on, outside the barrier.", text);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strcmp(text, "infernopractice") == 0 )
    {
        /*
         * `::infernopractice` -- the OSRS Wiki's Bow of Faerdhinen Inferno
         * setup (Inferno/Strategies, "Inventory Setups" > "Bowfa"; saved at
         * docs/minigames/inferno/sources/wiki/wiki_Inferno_Strategies.wikitext
         * :195-257), worn and carried slot for slot, then the player stood at
         * the Inferno entrance with the fire cape already sacrificed, so
         * Jump-in is on the menu.
         *
         * Worn: full crystal (helm, body, legs, shield) with the Ice ancient
         * sceptre (the table's own pick beside the blood one), Occult, Ava's
         * assembler, Rada's blessing 4 and Barrows gloves, with Echo boots and
         * a Ring of suffering (i) in place of the tab's Devout boots and (ri).
         * The tab's robes start in the backpack instead: Ahrim's robetop in
         * the crystal body's slot, and the robeskirt dropped (the tab's own
         * "can be dropped for additional supplies") for a ninth super restore
         * in the crystal legs' slot.
         * Carried, in the tab's order: Ahrim's robetop,
         * toxic blowpipe (dragon darts, the table's ammo), Bow of Faerdhinen,
         * divine rune pouch, a super restore, necklace of anguish, then 8
         * Saradomin brews, 8 super restores, 2 bastions, 3 prayer
         * regenerations and a stamina. The pouch holds the tab's runes for
         * Blood and Ice Barrage (soul 2000, blood/death/water 8000;
         * enum982_rune_pouch_rune 13, 8, 7, 2), and the book is Ancient.
         *
         * Prefixed by `::resetcharacter` like `::coxolmsolo` (anything worn
         * or carried is gone, stats restored), and so it also leaves any run
         * in progress. Levels are 99 across the board (Agility for the
         * crystal set's 50), with Rigour, Augury and Preserve unlocked and
         * Roving Elves complete (the crystal shield's wear requirement), and
         * Desert Treasure complete, which unlocks Ancient Magicks.
         */
        static const char* const kit[] = {
            "resetcharacter",
            "clearinv",
            "setlevel attack 99", "setlevel strength 99", "setlevel defence 99",
            "setlevel hitpoints 99", "setlevel prayer 99", "setlevel magic 99",
            "setlevel ranged 99", "setlevel agility 99",
            "setvar varbit_prayer_rigour_unlocked 1",
            "setvar varbit_prayer_augury_unlocked 1",
            "setvar varbit_prayer_preserve_unlocked 1",
            /* Ancient Magicks unlocked (spellbook_switch.rs2), then the book. */
            "setvar varbit_deserttreasure ^dt_complete",
            "setvar varbit_spellbook ^spellbook_ancient",
            "setvar varbit_inferno_sacrificed_firecape ^inferno_firecape_sacrificed",
            /* The crystal shield's wear gate (levelrequire.rs2). */
            "setvar varp_torirs_rovingelves_quest ^rovingelves_complete",
            "give crystal_helmet 1", "wield crystal_helmet",
            "give avas_assembler 1", "wield avas_assembler",
            "give occult_necklace 1", "wield occult_necklace",
            "give zeah_blessing_elite 1", "wield zeah_blessing_elite",
            "give ancient_sceptre_ice 1", "wield ancient_sceptre_ice",
            "give crystal_chestplate 1", "wield crystal_chestplate",
            "give crystal_platelegs 1", "wield crystal_platelegs",
            "give crystal_shield 1", "wield crystal_shield",
            "give hundred_gauntlets_level_10 1", "wield hundred_gauntlets_level_10",
            "give echo_boots 1", "wield echo_boots",
            "give nzone_zenyte_ring_enchanted 1", "wield nzone_zenyte_ring_enchanted",
            "clearinv",
            "give barrows_ahrim_body 1",
            "blowpipe dragon_dart 2000 2000",
            "give bow_of_faerdhinen_infinite 1",
            "give divine_rune_pouch 1",
            "give 4dose2restore 1",
            "give zenyte_necklace_enchanted 1",
            "give 4dosepotionofsaradomin 1", "give 4dose2restore 1",
            "give 4dosepotionofsaradomin 1", "give 4dosepotionofsaradomin 1",
            "give 4dose2restore 1", "give 4dose2restore 1",
            "give 4dosepotionofsaradomin 1", "give 4dosepotionofsaradomin 1",
            "give 4dose2restore 1", "give 4dose2restore 1",
            "give 4dosepotionofsaradomin 1", "give 4dosepotionofsaradomin 1",
            "give 4dose2restore 1", "give 4dose2restore 1",
            "give 4dosepotionofsaradomin 1",
            "give 4dosebastion 1", "give 4dose2restore 1",
            "give 4dose1prayer_regeneration 1", "give 4dosebastion 1",
            "give 4dosestamina 1",
            "give 4dose1prayer_regeneration 1", "give 4dose1prayer_regeneration 1",
            "setvar varbit_rune_pouch_type_1 13", "setvar varbit_rune_pouch_quantity_1 2000",
            "setvar varbit_rune_pouch_type_2 8", "setvar varbit_rune_pouch_quantity_2 8000",
            "setvar varbit_rune_pouch_type_3 7", "setvar varbit_rune_pouch_quantity_3 8000",
            "setvar varbit_rune_pouch_type_4 2", "setvar varbit_rune_pouch_quantity_4 8000",
            /* One north of the take-off tile, where the recorded Jump-in was
             * clicked from (inferno.rs2 ::infernojump, RSProx 3299). */
            "tele 0_39_79_0_60",
        };

        if( cheat_run_kit(srv, player, text, kit, sizeof(kit) / sizeof(kit[0])) !=
            TORIRSSERVER_TRIGGER_RAN )
            return TORIRSSERVER_TRIGGER_FAILED;
        say(srv, "::infernopractice: Bow of Faerdhinen kit on, at the Inferno entrance.");
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "clearinv", 8) == 0 )
    {
        /*
         * `::clearinv` — `::give` run backwards over the whole backpack.
         *
         * Why a quest suite needs it: the suite's fresh character
         * (fresh_lumbridge.ini) carries fourteen slots of kit, and a quest that has to
         * hold twenty of something (Sheep Shearer's twenty balls of wool)
         * cannot fit them. The 2026-09-19 Haiku pilot's author dropped those
         * fourteen one `player.drop` at a time, which is fourteen clicks of a
         * test that is not about dropping things and fourteen more ways for
         * it to go red.
         *
         * Emptied through `ToriRSServer_ContainerClearSlot`, the removal half
         * of the `ToriRSServer_ContainerAdd` `::give` uses thirty lines up,
         * for the same reason: the registry owns the dirty state
         * (torirs_server_container.h's Mutation banner), so the backpack's
         * listener sends its UPDATE_INV without this branch knowing a packet
         * exists. Writing `items[slot].obj_id = -1` here instead -- the shape
         * `SS_OP_INV_CLEAR` still has -- would empty the server's copy and
         * leave the client drawing the old backpack until something else
         * marked the row.
         *
         * The count is SLOTS emptied, not units: a stack of 100 coins is one
         * item to this line, which is the number a reader of the chatbox can
         * check against the cells that just went blank.
         */
        struct ToriRSServerContainer* backpack;
        int cleared = 0;
        int slot;

        backpack =
            ToriRSServer_ContainerResolve(srv, player, ToriRSServer_Ids()->inv_backpack);
        if( !backpack )
        {
            say(srv, "No backpack container.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        assert(backpack->items);
        for( slot = 0; slot < backpack->slots; slot++ )
        {
            if( backpack->items[slot].obj_id < 0 )
                continue;
            ToriRSServer_ContainerClearSlot(backpack, slot);
            cleared++;
        }
        say(srv, "Cleared %d item(s).", cleared);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "resetcharacter", 14) == 0 )
    {
        /*
         * `::resetcharacter [home | fixture <name>]` -- the clean start the
         * Scripts tab's "Reset character" applies before a script runs. What
         * it clears and what it leaves: reset_character_clean's banner above
         * RunCheatLadder. The reply is one line of counts; anything a clearer
         * needed that this pack does not declare is named in it.
         */
        struct ResetCharacterTally tally;
        char argument[16] = { 0 };
        char name[64] = { 0 };
        char path[512] = { 0 };
        char fixture_note[512] = { 0 };
        int fields = sscanf(text, "resetcharacter %15s %63s", argument, name);
        int home = 0;
        int fixture = 0;

        if( fields >= 1 )
        {
            if( strcmp(argument, "home") == 0 && fields == 1 )
                home = 1;
            else if( strcmp(argument, "fixture") == 0 && fields == 2 )
                fixture = 1;
            else
            {
                say(srv, "Usage: ::resetcharacter [home | fixture <name>]");
                return TORIRSSERVER_TRIGGER_FAILED;
            }
        }
        if( fixture && !reset_character_fixture_path(name, path, sizeof(path)) )
        {
            say(srv, "::resetcharacter: no fixture named '%s' (test/quests/fixtures, "
                     "test/raids/fixtures, $TORIRSSERVER_FIXTURES).", name);
            return TORIRSSERVER_TRIGGER_FAILED;
        }

        reset_character_clean(srv, player, &tally);
        if( home )
            ToriRSServer_WorldTeleport(srv, 0, g_home_x, g_home_z);
        if( fixture &&
            !reset_character_apply_fixture(srv, player, path, fixture_note, sizeof(fixture_note)) )
        {
            say(srv, "::resetcharacter: could not read fixture %s.", path);
            return TORIRSSERVER_TRIGGER_FAILED;
        }
        say(srv,
            "Reset character: %d backpack, %d worn emptied; %d stat(s) restored; %d effect "
            "var(s), %d timer(s), %d queue(s) cleared; %d proc(s)%s%s%s%s%s.",
            tally.backpack_slots, tally.worn_slots, tally.stats_restored, tally.vars_cleared,
            tally.timers_cleared, tally.queues_cleared, tally.procs_run,
            tally.raids_left[0] ? "; left " : "", tally.raids_left,
            home ? "; moved home" : "", tally.missing[0] ? "; missing: " : "", tally.missing);
        if( fixture )
            say(srv, "Reset character: fixture %s applied in place.", name);
        fprintf(stderr,
                "torirsserver: ::resetcharacter backpack=%d worn=%d stats=%d vars=%d timers=%d "
                "queues=%d procs=%d left='%s' home=%d missing='%s'%s\n",
                tally.backpack_slots, tally.worn_slots, tally.stats_restored, tally.vars_cleared,
                tally.timers_cleared, tally.queues_cleared, tally.procs_run, tally.raids_left, home,
                tally.missing, fixture_note);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "spawn", 5) == 0 )
    {
        /*
         * `::spawn <npc_name|id> [count]` — `::give` for npcs, and the same
         * argument ladder resolves it (`cheat_npc_from_name`): a bare id, the
         * cache's gameval, the display name underscored, then a unique
         * substring. `::spawn goblin`, `::spawn 3028`, `::spawn hill_giant 3`.
         *
         * `::npc <id>` below is the id-only ancestor and stays for the harnesses
         * that already spell one — the same relationship `::item` has to
         * `::give`. It also spawns onto level 3 rather than the player's, which
         * is a bug nobody hit because nobody spawns onto a plane they cannot
         * see; this one uses the player's level.
         *
         * The count is capped rather than trusted. An npc pool that is full
         * behaves like a world where nothing spawns, and a typo'd `::spawn
         * goblin 10000` is a long way from the branch it broke.
         */
        char arg[64] = { 0 };
        char suggest[256] = { 0 };
        int want = 1;
        int spawned = 0;
        int type;
        const struct ToriRSServerNpcInfo* info;

        if( sscanf(text, "spawn %63s %d", arg, &want) < 1 )
        {
            say(srv, "Usage: ::spawn <npc_name> [count]");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( want < 1 )
            want = 1;
        if( want > TORIRSSERVER_CHEAT_SPAWN_MAX )
            want = TORIRSSERVER_CHEAT_SPAWN_MAX;

        type = cheat_npc_from_name(arg, suggest, sizeof(suggest));
        if( type < 0 )
        {
            if( suggest[0] )
                say(srv, "Which %s? %s", arg, suggest);
            else
                say(srv, "No npc named '%s'.", arg);
            return TORIRSSERVER_TRIGGER_RAN;
        }
        info = ToriRSServer_NpcInfo(type);
        if( !ToriRSServer_NpcInfoKnown(type) )
        {
            /* Not a refusal: a spawn is allowed to name an npc this cache does
             * not describe (npc_spawn gives it the default config block), and a
             * content-only id is exactly that. Say so and carry on. */
            say(srv, "Npc %d ('%s') has no record in this cache; spawning anyway.",
                type, arg);
        }

        /* Side by side rather than stacked, so a count of three is three things
         * a player can see and click, and each takes its own collision. */
        for( int i = 0; i < want; i++ )
        {
            int slot =
                npc_spawn(srv, type, player->x + 1 + i, player->z + 1, player->level);
            if( slot < 0 )
                break;
            /* One instance, not a fixture: `::spawn` is a debugging `npc_add`,
             * so its npc is the command's the way a script's is the script's and
             * killing it is the end of it. A memset slot is the *world's*
             * (`EntityLifeCycle.RESPAWN` — see the field), which would stand
             * every test spawn back up `respawnrate` ticks later at the tile the
             * tester was standing on. */
            srv->npcs[slot].despawns_on_death = 1;
            spawned++;
        }
        if( spawned <= 0 )
            say(srv, "Could not spawn npc %d.", type);
        else
            say(srv, "Spawned %d x %s (%d) at %d,%d.", spawned,
                ToriRSServer_NpcInfoKnown(type) ? info->name : arg, type, player->x + 1,
                player->z + 1);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    /*
     * The sailing debug trio (docs/SAILING_PLAN.md S2.5).
     *
     * These exist to be driven from `[net:boot] cheat=` on a cold login with
     * nothing else set up, so each one finds what it needs rather than being
     * handed it: `::vesselspawn` picks a real ocean tile, sources the
     * deck and builds the instance; `::vesselsail` and `::vesselboard` find the
     * hull by taking the lowest live handle when no argument names one.
     *
     * Before the `item %d %d` / `tele %d %d` sscanf fallbacks below because
     * those match on shape rather than on a name, and a mistyped vessel
     * command should say so rather than fall through to a teleport.
     */
    if( strncmp(text, "vesselgoto", 10) == 0 )
    {
        /*
         * `::vesselgoto <x> <z> [level]` — teleport, under a name content does
         * not own.
         *
         * `::tele` is claimed by the content pack's `[debugproc,tele]`, which
         * takes a `level,mx,mz,lx,lz` coordinate and answers the packet before
         * the C ladder below ever sees it — so a capture harness driving
         * `[net:boot] cheat=` cannot reach the C `tele` branch at all, and the
         * failure is silent: the debugproc "ran", and the player did not move.
         * Absolute tiles here because that is what `::vesselwater` prints and
         * what `::vesselspawnat` takes, and a capture that has to convert
         * between two coordinate systems gets one of them wrong.
         */
        int to_x = -1;
        int to_z = -1;
        int to_level = player->level;

        if( sscanf(text, "vesselgoto %d %d %d", &to_x, &to_z, &to_level) < 2 )
        {
            say(srv, "Usage: ::vesselgoto <x> <z> [level]");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        ToriRSServer_WorldTeleport(srv, to_level, to_x, to_z);
        fprintf(
            stderr, "vesselgoto: player at %d,%d level %d\n", player->x, player->z,
            player->level);
        say(srv, "Teleported to %d,%d level %d.", to_x, to_z, to_level);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "vesselwater", 11) == 0 )
    {
        /*
         * `::vesselwater [radius]` — print the sailable tiles around the
         * caller as ASCII, one line per row, z descending so the picture reads
         * like the world map (north at the top).
         *
         * Finding real water is otherwise guesswork. Only the map's BLOCK
         * setting becomes COLL_FLAG_FLOOR, and no screenshot can tell "the
         * hull is floating on the sea" apart from "the hull is parked on grass
         * that `::vesselspawn` stamped sailable" — so a capture of a boat on
         * water has to be aimed at tiles the CACHE calls water, and this is
         * how those are found. It reads the built scene, which is the only
         * place collision exists at all.
         */
        int radius = 24;

        sscanf(text, "vesselwater %d", &radius);
        if( radius < 1 )
            radius = 1;
        /* The built scene is 104 tiles wide. Past its edge SceneTileFlags reads
         * 0 and every tile prints as land, which is a lie rather than a map. */
        if( radius > 50 )
            radius = 50;

        fprintf(
            stderr,
            "vesselwater: level %d centre %d,%d radius %d "
            "('~' sailable, '.' not, '@' the caller)\n",
            player->level, player->x, player->z, radius);
        for( int dz = radius; dz >= -radius; dz-- )
        {
            char row[128];
            int n = 0;

            for( int dx = -radius; dx <= radius; dx++ )
            {
                int sailable = ToriRSServer_VesselTileSailable(
                    player->level, player->x + dx, player->z + dz);

                row[n++] = (dx == 0 && dz == 0) ? '@' : (sailable ? '~' : '.');
            }
            row[n] = '\0';
            fprintf(stderr, "vesselwater: %5d %s\n", player->z + dz, row);
        }
        say(srv, "Sailability around %d,%d dumped to stderr.", player->x, player->z);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    /*
     * Before the `vesselspawn` branch below, which matches on an 11-character
     * prefix and would otherwise swallow this name and read its arguments as
     * a size pair.
     */
    if( strncmp(text, "vesselspawnat", 13) == 0 )
    {
        /*
         * `::vesselspawnat <x> <z> [size_x] [size_z] [config]` builds
         * the same furnished boat as vesselspawn at a chosen ocean position.
         * Both commands validate the complete hull against the boat map;
         * neither changes terrain or player collision flags.
         */
        int at_x = -1;
        int at_z = -1;
        int size_x = 16;
        int size_z = 24;
        int config_id = 9;
        int src_x = VESSEL_DECK_TEMPLATE_X;
        int src_z = VESSEL_DECK_TEMPLATE_Z;
        /*
         * Initial yaw in 2048-space, and the reason this argument exists.
         *
         * A hull spawns pointing south and only `vesselsail` ever turns it —
         * at `turn_rate` units a tick, toward a heading, and then it sails off
         * on that heading. So there was no way to photograph the same boat at
         * a chosen angle: filming the turn gives you whichever yaws happened to
         * fall on a captured frame, and the hull leaves the frame while you
         * wait. Spawning AT an angle makes each of the sixteen compass
         * headings a separate, repeatable still.
         *
         * Sixteen hulls at once would be the obvious alternative and it does
         * not fit: the wire publishes 15 world-view ids (struct
         * ToriRSServerVessel::view_id), so the sixteenth boat would be spawned,
         * sailable, and invisible.
         */
        int angle = 0;
        /* Wire priority group (spawn-trailer ownerTypeIndex; draw order
         * 2,0,1 and the C4 group-1 flatten rules). Spawn-time because the
         * update records carry no flags — a hull's group cannot change after
         * the client hears the spawn. Exists so the group-1 overlap arm has
         * a live fixture at all (docs/sailing_coverage.csv SAIL-32). */
        int prio = 0;
        int handle;
        struct ToriRSServerVessel* vessel;
        int zones_x = 0;
        int zones_z = 0;
        int base_tile_x = 0;
        int base_tile_z = 0;

        if( sscanf(
                text, "vesselspawnat %d %d %d %d %d %d %d %d %d", &at_x, &at_z, &size_x,
                &size_z, &config_id, &src_x, &src_z, &angle, &prio) < 2 )
        {
            say(srv,
                "Usage: ::vesselspawnat <x> <z> [size_x] [size_z] [config] "
                "[src_x] [src_z] [angle 0-2047] [prio 0-2]");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( prio < 0 )
            prio = 0;
        if( prio > 2 )
            prio = 2;
        /* Cheat text is runtime input, and VesselSpawn's / the deck fill's
         * contracts assert on these — guard here, at the call site that
         * knows the data is typed. */
        if( at_x < 0 || at_z < 0 || config_id < 0 || src_x < 0 || src_z < 0 )
        {
            say(srv, "Coordinates, config and deck source must be non-negative.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( size_x < 1 )
            size_x = 1;
        if( size_z < 1 )
            size_z = 1;
        if( size_x > 96 )
            size_x = 96;
        if( size_z > 96 )
            size_z = 96;
        /*
         * Wrap rather than clamp: yaw is cyclic, so -128 and 2048 are the two
         * spellings a caller stepping a compass round is most likely to reach,
         * and clamping either would silently photograph the wrong boat.
         */
        angle %= TORIRSSERVER_VESSEL_ANGLE_UNITS;
        if( angle < 0 )
            angle += TORIRSSERVER_VESSEL_ANGLE_UNITS;

        handle = ToriRSServer_VesselSpawn(
            srv, config_id, size_x, size_z, player->level, at_x, at_z, angle);
        if( handle == 0 )
        {
            say(srv, "No deck instance free — the map-instance pool is full.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        vessel = ToriRSServer_VesselGet(srv, handle);
        if( !ToriRSServer_VesselCanOccupy(vessel, vessel->fine_x, vessel->fine_z, vessel->angle) )
        {
            ToriRSServer_VesselFree(srv, handle);
            say(srv, "The entire hull must fit in clear ocean water.");
            return TORIRSSERVER_TRIGGER_RAN;
        }

        vessel->priority = prio;
        if( vessel->view_id == 0 )
        {
            say(srv, "Vessel %d spawned, but all 15 world-view ids are taken; "
                     "it will not appear on any client.",
                handle);
            return TORIRSSERVER_TRIGGER_RAN;
        }

        ToriRSServer_VesselDeckZones(vessel, &zones_x, &zones_z);
        ToriRSServer_MapInstanceBase(vessel->instance, &base_tile_x, &base_tile_z);
        {
            struct ToriRSServerDeckBuilt built;

            vessel_deck_build(srv, vessel, src_x, src_z, &built);
            vessel_deck_furnished_run(srv, vessel, &built);
        }

        fprintf(
            stderr,
            "vesselspawnat: vessel %d view %d at %d,%d level %d angle %d "
            "(heading %d/16); deck %dx%d zones from %d,%d; centre tile "
            "sailable=%d (unstamped)\n",
            handle, vessel->view_id, at_x, at_z, player->level, vessel->angle,
            vessel->angle / TORIRSSERVER_VESSEL_HEADING_STEP, zones_x, zones_z,
            src_x, src_z,
            ToriRSServer_VesselTileSailable(player->level, at_x, at_z));
        say(srv, "Vessel %d (config %d, view %d) at %d,%d angle %d; deck %d,%d.",
            handle, config_id, vessel->view_id, at_x, at_z, vessel->angle,
            base_tile_x, base_tile_z);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "vesselspawn", 11) == 0 )
    {
        /*
         * `::vesselspawn [tier]` — one of the three PLAYER boats beside the
         * player, in real ocean, with a furnished deck. Tier 1 is the
         * raft (config 1, 1x3), 2 the skiff (config 2, 2x5), 3 the sloop
         * (config 3, 3x10) — the archive-72 records whose bounds match the
         * wiki's Raft/Skiff/Sloop deck sizes exactly, each with its own
         * minimap sprite (7288/7289/7290). Default is the skiff, the hull
         * every capture in docs/sailing_coverage.csv already films.
         *
         * The long form `::vesselspawn <size_x> <size_z> <config> <src_x>
         * <src_z>` is kept for harnesses that need an arbitrary hull (the
         * 16x24 "The Zenith" is config 9 from the ship template at
         * VESSEL_DECK_TEMPLATE_X,_Z). Sizes are TILES; the wire's size
         * nibbles are ZONES, so a 2x3-tile ask still reserves an 8x8 deck
         * box.
         *
         * Deck sources are zones of the staging squares m60_99/m60_100 —
         * found by probing (the square is a grid of parked hulls): the log
         * raft at 3872,6456, the rowboat at 3840,6448, the wide hull at
         * 3880,6432.
         */
        static const struct
        {
            int config_id;
            int size_x;
            int size_z;
            int src_x;
            int src_z;
        } k_tiers[] = {
            { 1, 1, 3, 3840, 6456 },  /* raft */
            { 2, 2, 5, 3840, 6448 },  /* skiff */
            { 3, 3, 10, 3840, 6432 }, /* sloop */
        };
        int size_x = -1;
        int size_z = -1;
        int config_id = -1;
        int src_x = -1;
        int src_z = -1;
        int tile_x;
        int tile_z;
        int handle;
        struct ToriRSServerVessel* vessel;
        int zones_x = 0;
        int zones_z = 0;
        int base_tile_x = 0;
        int base_tile_z = 0;
        int argc = sscanf(
            text, "vesselspawn %d %d %d %d %d", &size_x, &size_z, &config_id, &src_x,
            &src_z);

        if( argc < 3 )
        {
            /* Tier form: zero args = skiff, one arg = that tier. */
            int tier = argc == 1 ? size_x : 2;

            if( tier < 1 || tier > 3 )
            {
                say(srv, "Usage: ::vesselspawn [tier 1-3] — 1 raft, 2 skiff, "
                         "3 sloop; or the long form <size_x> <size_z> <config> "
                         "<src_x> <src_z>.");
                return TORIRSSERVER_TRIGGER_RAN;
            }
            config_id = k_tiers[tier - 1].config_id;
            size_x = k_tiers[tier - 1].size_x;
            size_z = k_tiers[tier - 1].size_z;
            src_x = k_tiers[tier - 1].src_x;
            src_z = k_tiers[tier - 1].src_z;
        }
        else
        {
            if( config_id < 0 )
                config_id = 9;
            if( src_x < 0 )
                src_x = VESSEL_DECK_TEMPLATE_X;
            if( src_z < 0 )
                src_z = VESSEL_DECK_TEMPLATE_Z;
        }
        if( size_x < 1 )
            size_x = 1;
        if( size_z < 1 )
            size_z = 1;
        /* The wire's size nibbles are zone counts; 15 zones is the widest view
         * an id can name, and the client's descriptor grid is narrower still. */
        if( size_x > 96 )
            size_x = 96;
        if( size_z > 96 )
            size_z = 96;

        tile_x = player->x + 3;
        tile_z = player->z + 3;
        if( !ToriRSServer_VesselTileSailable(player->level, tile_x, tile_z) )
        {
            /* A cold-login sailing fixture starts in the actual Port Sarim
             * ocean. Moving the fixture never rewrites terrain/collision. */
            ToriRSServer_WorldTeleport(srv, 0, 3072, 3160);
            tile_x = 3072;
            tile_z = 3160;
        }

        handle = ToriRSServer_VesselSpawn(
            srv, config_id, size_x, size_z, player->level, tile_x, tile_z, 0);
        if( handle == 0 )
        {
            say(srv, "No deck instance free — the map-instance pool is full.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        vessel = ToriRSServer_VesselGet(srv, handle);
        if( !ToriRSServer_VesselCanOccupy(vessel, vessel->fine_x, vessel->fine_z, vessel->angle) )
        {
            ToriRSServer_VesselFree(srv, handle);
            say(srv, "The entire hull must fit in clear ocean water.");
            return TORIRSSERVER_TRIGGER_RAN;
        }


        if( vessel->view_id == 0 )
        {
            say(srv, "Vessel %d spawned, but all 15 world-view ids are taken; "
                     "it will not appear on any client.",
                handle);
            return TORIRSSERVER_TRIGGER_RAN;
        }

        /* The deck's terrain, one template zone per deck zone. An unset zone
         * decodes to 0 = void and the client draws nothing there, so a deck
         * bigger than the template still gets filled — it just repeats the
         * template's far edge past the ship's stern. */
        ToriRSServer_VesselDeckZones(vessel, &zones_x, &zones_z);
        ToriRSServer_MapInstanceBase(vessel->instance, &base_tile_x, &base_tile_z);
        {
            struct ToriRSServerDeckBuilt built;

            vessel_deck_build(srv, vessel, src_x, src_z, &built);
            vessel_deck_furnished_run(srv, vessel, &built);
        }

        say(srv, "Vessel %d (config %d, view %d) at %d,%d; deck %d,%d.", handle,
            config_id, vessel->view_id, tile_x, tile_z, base_tile_x, base_tile_z);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "vesselsail", 10) == 0 )
    {
        /*
         * `::vesselsail [heading] [tier] [handle]` — put a hull under way so
         * the op-2 delta path runs.
         *
         * Tier 1 by default (64 fine units, half a tile per tick): slow enough
         * that the client's 30-cycle interpolator is visibly interpolating
         * rather than snapping, which is the thing a capture is filming.
         */
        int heading = 4;
        int tier = 1;
        int handle = 0;
        struct ToriRSServerVessel* vessel;

        sscanf(text, "vesselsail %d %d %d", &heading, &tier, &handle);
        vessel = handle > 0 ? ToriRSServer_VesselGet(srv, handle)
                            : ToriRSServer_VesselByView(srv, 1);
        if( !vessel )
        {
            say(srv, "No such vessel. ::vesselspawn first.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        int old_sail_mode = vessel->sails_set && !vessel->reversing
            ? (vessel->speed_tier > 1 ? 2 : 1) : 0;
        ToriRSServer_VesselSetHeading(vessel, heading & 15);
        ToriRSServer_VesselSetSpeed(vessel, tier < 1 ? 1 :
            (tier > TORIRSSERVER_VESSEL_SPEED_TIER_MAX ? TORIRSSERVER_VESSEL_SPEED_TIER_MAX : tier));
        /* "Under way" includes the sails: this cheat predates the launch-model
         * sail gate and every harness that calls it expects motion. */
        vessel->sails_set = 1;
        vessel->reversing = 0;
        if( old_sail_mode != (vessel->speed_tier > 1 ? 2 : 1) )
        {
            int32_t visual_handle = vessel->index;
            ToriRSServer_ScriptsRunProc(srv, "[proc,sailing_sail_visual_on]", &visual_handle, 1);
        }
        say(srv, "Vessel %d sailing heading %d at tier %d.", vessel->index,
            heading & 15, tier);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "vesselboard", 11) == 0 )
    {
        /*
         * `::vesselboard [handle] [level]` — stand the caller on the deck.
         *
         * A deck tile is an ordinary absolute tile inside the instance's
         * reservation, so boarding is a plain teleport: nothing about the
         * player becomes special, and `ToriRSServer_VesselAtTile` answers "is
         * this player aboard" from the pool afterwards. The projection that
         * makes the shore see them is recomputed by
         * `ToriRSServer_WorldRefreshObservation` on the next tick.
         *
         * `level` because the client draws a rider at their OWN plane inside
         * the boat's world (the deob's rule — the config's plane opcode is a
         * click-plane selector, not a placement), so boarding a hull whose
         * walkable deck is authored above plane 0 — config 9's main deck is
         * plane 1 — is a teleport to THAT plane. Real content decides this
         * per gangplank; the cheat takes it as an argument.
         */
        int handle = 0;
        int level = 0;
        struct ToriRSServerVessel* vessel;
        int base_tile_x = 0;
        int base_tile_z = 0;

        int level_given = sscanf(text, "vesselboard %d %d", &handle, &level) >= 2;

        if( level < 0 )
            level = 0;
        if( level > 3 )
            level = 3;
        vessel = handle > 0 ? ToriRSServer_VesselGet(srv, handle)
                            : ToriRSServer_VesselByView(srv, 1);
        if( !vessel )
        {
            say(srv, "No such vessel. ::vesselspawn first.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        /* Default to the config's DECK plane — the walkable planking (plane
         * 1 on every real boat). Plane 0 is the hull SHELL, whose collision
         * is solid: a rider boarded there could not walk one tile, which is
         * exactly "pathing on the boat does not work". */
        if( !level_given )
        {
            if( !ToriRSServer_VesselBoardPlayer(srv, player, vessel) )
                say(srv, "Vessel %d has no clear deck tile to board.", vessel->index);
            else
                say(srv, "Boarded vessel %d at %d,%d level %d.", vessel->index,
                    player->x, player->z, player->level);
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( !ToriRSServer_MapInstanceBase(vessel->instance, &base_tile_x, &base_tile_z) )
        {
            say(srv, "Vessel %d has no deck instance.", vessel->index);
            return TORIRSSERVER_TRIGGER_RAN;
        }
        /* The DECK-BOX centre (zone-rounded, the box the client's descent is
         * centred on), not the hull-size half: for a hull smaller than its
         * zone reservation the two differ by (zones*8 - size)/2 tiles, and
         * the size-half tile lands beside the template's planking. */
        {
            int cx = base_tile_x + ((vessel->size_x_tiles + 7) / 8) * 4;
            int cz = base_tile_z + ((vessel->size_z_tiles + 7) / 8) * 4;

            ToriRSServer_WorldTeleport(srv, level, cx, cz);
            say(srv, "Boarded vessel %d at %d,%d level %d.", vessel->index, cx, cz, level);
        }
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "vesselop", 8) == 0 )
    {
        /*
         * `vesselop <view> <op>` — a hull's right-click config op, sent by
         * the client's minimenu (SAILING_PLAN C5.2). The archive-72 op
         * strings are client-side labels; what an op DOES is content's to
         * bind. The engine answers the one op the cache actually authors —
         * "Board", slot 0 on "The Zenith" — by boarding, and says so for the
         * rest rather than silently eating a click.
         */
        int view = 0;
        int op = 0;

        if( sscanf(text, "vesselop %d %d", &view, &op) != 2 )
        {
            say(srv, "Usage: vesselop <view> <op>");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        vessel_op(srv, view, op);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "vesselseq", 9) == 0 )
    {
        /*
         * `::vesselseq <view> <seq> [delay]` — play a one-shot seq on a hull
         * (WORLDENTITY_INFO updateFlags 0x1; the cache's sink anims are
         * 13425/13427/13429 for the raft/skiff/sloop). 65535 is the wire's
         * explicit clear. Content's handle onto the same field once a real
         * sinking exists.
         */
        int view = 0;
        int seq = -1;
        int delay = 0;
        struct ToriRSServerVessel* vessel;

        if( sscanf(text, "vesselseq %d %d %d", &view, &seq, &delay) < 2 )
        {
            say(srv, "Usage: ::vesselseq <view> <seq> [delay ticks]");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( seq < 0 || seq > 65535 || delay < 0 || delay > 255 )
        {
            say(srv, "Seq must be 0-65535 (65535 clears), delay 0-255.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        vessel = ToriRSServer_VesselByView(srv, view);
        if( !vessel )
        {
            say(srv, "That vessel is gone.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        vessel->seq_id = seq;
        vessel->seq_delay = delay;
        vessel->seq_stamp++;
        say(srv, "Vessel %d plays seq %d (delay %d).", vessel->index, seq, delay);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "helm", 4) == 0 )
    {
        /*
         * `::helm` — take (or leave) the helm of the vessel under your feet.
         *
         * The launch model's "click the helm at the back of your boat →
         * navigate" (docs/SAILING.md §7), as a command because the deck's
         * helm LOC is not clickable yet (C5.2's non-terrain half). While
         * navigating, ground clicks steer (see handle_move) and the
         * sails/speed/reverse commands below are live.
         */
        struct ToriRSServerVessel* vessel =
            ToriRSServer_VesselAtTile(srv, player->x, player->z);

        if( player->navigating_vessel != 0 )
        {
            player->navigating_vessel = 0;
            say(srv, "You step away from the helm.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( !vessel )
        {
            say(srv, "You are not aboard a vessel.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        player->navigating_vessel = vessel->index;
        player->navigating_vessel_serial = vessel->serial;
        /* Hold the current heading so turning and reversing act immediately —
         * entering navigation is not a movement order in itself. */
        ToriRSServer_VesselSetHeading(
            vessel,
            ((vessel->angle + TORIRSSERVER_VESSEL_HEADING_STEP / 2) /
             TORIRSSERVER_VESSEL_HEADING_STEP) &
                15);
        say(srv, "You take the helm of vessel %d. Click the water to steer; "
                 "::sails, ::speedup, ::speeddown, ::reverse.",
            vessel->index);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "sails", 5) == 0 )
    {
        /* `::sails` — the instant go/stop toggle (docs/SAILING.md §7). */
        struct ToriRSServerVessel* vessel = player_helm_vessel(srv, player);

        if( !vessel )
        {
            say(srv, "You are not at a helm. ::helm first.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        vessel->sails_set = !vessel->sails_set;
        if( vessel->sails_set )
            vessel->reversing = 0;
        int32_t visual_handle = vessel->index;
        ToriRSServer_ScriptsRunProc(srv, "[proc,sailing_sail_visual_on]", &visual_handle, 1);
        say(srv, "Sails %s.", vessel->sails_set ? "set" : "un-set");
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "speedup", 7) == 0 || strncmp(text, "speeddown", 9) == 0 )
    {
        /* The speed stepper: 0.5 tiles/tick per notch, hull-capped at the
         * tier ceiling (docs/SAILING.md §7). */
        struct ToriRSServerVessel* vessel = player_helm_vessel(srv, player);
        int up = text[5] == 'u';

        if( !vessel )
        {
            say(srv, "You are not at a helm. ::helm first.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( up && vessel->speed_tier * 64 < vessel->base_speed_fine )
            vessel->speed_tier++;
        else if( !up && vessel->speed_tier > TORIRSSERVER_VESSEL_SPEED_TIER_MIN )
            vessel->speed_tier--;
        int32_t visual_handle = vessel->index;
        ToriRSServer_ScriptsRunProc(srv, "[proc,sailing_sail_visual_on]", &visual_handle, 1);
        say(srv, "Speed %d.%d tiles per tick.", vessel->speed_tier / 2,
            (vessel->speed_tier % 2) ? 5 : 0);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "reverse", 7) == 0 )
    {
        /* Only with the sails un-set — the wiki's stationary nudge. */
        struct ToriRSServerVessel* vessel = player_helm_vessel(srv, player);

        if( !vessel )
        {
            say(srv, "You are not at a helm. ::helm first.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( vessel->sails_set )
        {
            say(srv, "Un-set the sails before reversing.");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        vessel->reversing = !vessel->reversing;
        int32_t visual_handle = vessel->index;
        ToriRSServer_ScriptsRunProc(srv, "[proc,sailing_sail_visual_on]", &visual_handle, 1);
        say(srv, "%s.", vessel->reversing ? "Reversing" : "Holding");
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( strncmp(text, "vesselstep", 10) == 0 )
    {
        /*
         * `::vesselstep <dx> <dz>` — walk the caller a few tiles from where
         * they stand, through the ordinary route machinery.
         *
         * Exists for the deck: a rider's tiles are pool coordinates and deck
         * clicks are not wired client-side yet (SAILING_PLAN C5.2), so this is
         * the only way to exercise "a rider walks the deck while the hull
         * sails" end to end from a capture harness. On land it is just a walk.
         */
        int dx = 0;
        int dz = 0;

        if( sscanf(text, "vesselstep %d %d", &dx, &dz) < 2 )
        {
            say(srv, "Usage: ::vesselstep <dx> <dz>");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        ToriRSServer_WorldWalkTo(srv, player->x + dx, player->z + dz);
        say(srv, "Stepping to %d,%d.", player->x + dx, player->z + dz);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    /*
     * `::goto <x> <z> [level]` — an absolute tile, with the plane as an
     * optional third integer (0-3, default 0).
     *
     * THE NAME IS NOT `tele`, AND THAT IS THE WHOLE POINT. `::tele` is claimed
     * by the content pack's `[debugproc,tele]` (cheat_tele.rs2), which is
     * dispatched before this ladder ever sees the line and takes ONE word:
     * `::tele 2951 3450 0` reads "2951" into its string parameter, fails to
     * resolve it as a destination name or a `level_mx_mz_lx_lz` literal, and
     * answers RAN having moved nobody. Measured on this tree 2026-09-19
     * (build/quest_gate/g1probe): "::tele - nowhere called 2951", player still
     * on 3206,3233. So the `tele %d %d` fallback below is unreachable in this
     * content pack -- it is kept, and given the same optional plane, only so
     * that the two spellings cannot disagree -- and a quest driver that needs
     * to put the player on a Quest Helper WorldPoint has to call a word
     * content does not own. `::vesselgoto` chose one for the sailing harness
     * for exactly this reason and says so; this is the same move, under a name
     * that is about the tile rather than about a boat.
     *
     * A plane outside 0-3 is a TYPO, not a contract violation: it arrives from
     * a human at a chatbox (or from a generated test's WorldPoint), so it earns
     * a message and a RAN verdict, never an assert -- the assert would abort a
     * server because somebody mistyped a cheat.
     *
     * The move goes through ToriRSServer_WorldTeleport so the plane change,
     * the scene rebuild and any instance the player is standing in are the
     * engine's business, the same call `::vesselgoto` makes.
     */
    if( strncmp(text, "goto", 4) == 0 )
    {
        int to_x = -1;
        int to_z = -1;
        int to_level = 0;

        if( sscanf(text, "goto %d %d %d", &to_x, &to_z, &to_level) < 2 )
        {
            say(srv, "Usage: ::goto <x> <z> [level 0-3]");
            return TORIRSSERVER_TRIGGER_RAN;
        }
        if( to_level < 0 || to_level > 3 )
        {
            say(srv, "::goto - level must be 0-3, not %d.", to_level);
            return TORIRSSERVER_TRIGGER_RAN;
        }
        cheat_teleport_stop_action(srv, player);
        ToriRSServer_WorldTeleport(srv, to_level, to_x, to_z);
        say(srv, "Teleported to %d,%d,%d.", to_x, to_z, to_level);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    if( sscanf(text, "item %d %d", &obj_id, &count) >= 1 )
    {
        int slot = inv_first_free(player);
        /* `::give` clamps its count the same way. A typed 0 means the typist
         * wants one of the thing, not an empty cell announced as "Spawned". */
        if( count < 1 )
            count = 1;
        if( slot >= 0 )
        {
            inv_set(player, slot, obj_id, count);
            say(srv, "Spawned %s.", ToriRSServer_ObjInfo(obj_id)->name);
        }
        return TORIRSSERVER_TRIGGER_RAN;
    }
    /* The same move as `::goto` above, under the word the content pack claims
     * first -- see that branch for why this one cannot be reached from a
     * chatbox or from `t.cheat` while cheat_tele.rs2 exists. `tele_level`
     * defaults to 0 rather than to the player's current plane so that the two
     * spellings mean the same thing: a tile pair with no plane is the ground
     * floor, wherever the typist happens to be standing. */
    /* `::seedrandom <n>`: this player's own random stream (the one its
     * scripts draw from) set from n. A test that builds a raid by cheat sends
     * it in the same tick, so the build draws the same numbers on both lanes
     * whatever per-tick draws the player made before (a cheat lands a tick
     * apart on the live and scriptrun lanes; CoX ::coxtest, 2026-10-18). */
    {
        unsigned long long seed_value;

        if( sscanf(text, "seedrandom %llu", &seed_value) == 1 )
        {
            struct ToriRSServerRandomStream* stream = ToriRSServer_WorldPlayerRandom(player);

            stream->script = ((uint64_t)seed_value ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1);
            stream->engine = (uint32_t)(seed_value * 2654435761u) | 1u;
            say(srv, "Random seeded %llu.", seed_value);
            return TORIRSSERVER_TRIGGER_RAN;
        }
    }
    tile_level = 0;
    if( sscanf(text, "tele %d %d %d", &tile_x, &tile_z, &tile_level) >= 2 )
    {
        if( tile_level < 0 || tile_level > 3 )
        {
            say(srv, "::tele - level must be 0-3, not %d.", tile_level);
            return TORIRSSERVER_TRIGGER_RAN;
        }
        cheat_teleport_stop_action(srv, player);
        ToriRSServer_WorldTeleport(srv, tile_level, tile_x, tile_z);
        say(srv, "Teleported to %d,%d,%d.", tile_x, tile_z, tile_level);
        return TORIRSSERVER_TRIGGER_RAN;
    }
    if( sscanf(text, "npc %d", &npc_type) == 1 )
    {
        int slot = npc_spawn(srv, npc_type, player->x + 1, player->z + 1, 3);
        /* The id-only ancestor of `::spawn`, and one instance for the same
         * reason — see there. */
        if( slot >= 0 )
            srv->npcs[slot].despawns_on_death = 1;
        say(srv, "Spawned npc %d.", npc_type);
        return TORIRSSERVER_TRIGGER_RAN;
    }

    return TORIRSSERVER_TRIGGER_NONE;
}

/*
 * One cheat line, dispatched the way this server has always dispatched one:
 * content first, then the C ladder.
 *
 * Shared by the packet handler and by `ToriRSServer_RunCheatForTest` so the
 * two can never drift -- a test that reaches a cheat through a different
 * dispatch order is testing a program nobody runs.
 *
 * `text` arrives with the client's leading "::" already removed and with the
 * server-side "~" namespace escape already stripped (both are the caller's
 * job, because only the caller knows which of the two it was handed).
 */
static enum ToriRSServerTriggerResult
cheat_dispatch(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* text)
{
    enum ToriRSServerTriggerResult result;

    assert(srv);
    assert(player);
    assert(text);

    /*
     * Content first, exactly as `[if_button]` is dispatched: a `[debugproc,
     * <name>]` in the tree claims the line before any branch of the ladder
     * sees it.
     *
     * That order is what makes a cheat writable without touching the engine,
     * and it is the reference's own -- LostCity has no C-side cheat that a
     * debugproc could not replace, and everything it ships as content is one.
     * `::pray` used to be a branch here; it is
     * skill_prayer/scripts/cheat_prayer.rs2 now, and it toggles a prayer
     * through the same proc the prayer book's button does.
     */
    /*
     * Always logged, not gated on verbose.
     *
     * Once a cheat reaches the server, no matching `[debugproc]`, a completed
     * one, and an aborted one must be different outcomes. A line the client
     * consumed locally is a fourth case and deliberately produces no server
     * log; packet telemetry is what distinguishes that boundary. This result
     * makes every server-side outcome explicit rather than letting an abort
     * masquerade as an unknown command.
     *
     * If ::crystal_set ever appears to Cry or stays silent, use
     * ::~crystal_set with a pristine cache; do not start debugging here:
     * docs/CRYSTAL_SET_COMMAND.md records the client-local interception and the
     * exact packet boundary that proves whether this function ran.
     */
    result = (enum ToriRSServerTriggerResult)ToriRSServer_ScriptsRunDebugproc(srv, text);

    fprintf(stderr, "torirsserver: cheat '%s' -> debugproc %s\n",
            text,
            result == TORIRSSERVER_TRIGGER_RAN
                ? "ran"
                : result == TORIRSSERVER_TRIGGER_FAILED ? "FAILED" : "not found");
    if( result == TORIRSSERVER_TRIGGER_FAILED )
    {
        say(srv, "Command ::~%s failed — see the server log.", text);
        return TORIRSSERVER_TRIGGER_FAILED;
    }
    if( result == TORIRSSERVER_TRIGGER_RAN )
        return TORIRSSERVER_TRIGGER_RAN;

    return ToriRSServer_RunCheatLadder(srv, player, text);
}

/*
 * quest-driver: t.cheat, in-process. Owner: core-scheduler (docs/ARCHITECT.md).
 *
 * `ToriRSServer_RunDebugprocForTest` above is half of what a cheat is, and the
 * half a quest test needs least: the engine ladder is where `::give`,
 * `::setlevel`, `::spawn`, `::setvar` and `::kill` live, and none of them was
 * reachable from a test until this existed. This is the SAME dispatch
 * `handle_cheat` performs -- content first, then the ladder -- with the verdict
 * returned rather than written to a socket.
 *
 * NONE is a real answer and the important one: it means nothing in the server
 * understood the line, which `t.cheat` reports as `no_row` and the quest
 * runner's setup loop turns into a FAIL row rather than a silent skip.
 */
enum ToriRSServerTriggerResult
ToriRSServer_RunCheatForTest(
    struct ToriRSServer* srv,
    const char* line)
{
    char text[128];
    enum ToriRSServerTriggerResult result;

    assert(srv);
    assert(line);
    assert(srv->active_player);

    snprintf(text, sizeof(text), "%s", line);
    /* `::~foo` reaches handle_cheat as `~foo` because the real client strips
     * only the "::". DriveCore_Cheat strips the "::" for the same reason, so
     * this sees the same string the packet path sees and strips the same one
     * thing off it. memmove includes the NUL. */
    if( text[0] == '~' )
        memmove(text, text + 1, strlen(text));

    /* In the tick log exactly as handle_cheat logs the packet's: the live
     * leader runs its cheats here, every other seat and every scriptrun bot
     * through the packet, and the two land on the same tick (relay rc,
     * 2026-10-10), so the rows must compare equal across lanes. */
    {
        char label[TORIRSSERVER_TICKLOG_LABEL_MAX];
        snprintf(label, sizeof(label), "[cheat %s]", text);
        ToriRSServer_TicklogInput(srv, srv->active_player, -2, 0, -1, label);
    }

    result = cheat_dispatch(srv, srv->active_player, text);
    if( result == TORIRSSERVER_TRIGGER_NONE )
        say(srv, "Unknown command: %s", text);
    return result;
}

void
handle_cheat(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    char text[128];

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    /* net_out_client_cheat writes the body newline-terminated, without the
     * leading "::". */
    rsprot_gstrnl_copy(&buf, text, sizeof(text));

    /* Before anything runs or is logged as run: a client only sends this for
     * staff, so a player's CLIENT_CHEAT is a modified client. Logged, so an
     * operator can see it was tried; the player is told nothing, as a packet
     * the real client would never send gets no answer. */
    if( !ToriRSServer_PlayerMayCheat(srv, srv->active_player) )
    {
        fprintf(stderr, "torirsserver: %s is not staff; refused cheat '%s'\n",
                srv->active_player->display_name, text);
        return;
    }

    /* `::~foo` arrives as `~foo`: the client owns/removes `::`, while `~` is
     * the explicit server-side namespace escape. memmove includes the NUL. */
    if( text[0] == '~' )
        memmove(text, text + 1, strlen(text));

    /* The command in the tick log (trigger -2): a harness's ::synctimers and
     * ::tobsyncroom set every clock a comparison of two lanes depends on, and
     * no row said on which tick either one ran. */
    {
        char label[TORIRSSERVER_TICKLOG_LABEL_MAX];
        snprintf(label, sizeof(label), "[cheat %s]", text);
        ToriRSServer_TicklogInput(srv, srv->active_player, -2, 0, -1, label);
    }

    if( cheat_dispatch(srv, srv->active_player, text) == TORIRSSERVER_TRIGGER_NONE )
        say(srv, "Unknown command: %s", text);
}


void
ToriRSServer_WorldTeleport(
    struct ToriRSServer* srv,
    int level,
    int abs_x,
    int abs_z)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    struct ToriRSServerVessel* old_boat = ToriRSServer_VesselAtTile(srv, player->x, player->z);
    if( old_boat && ToriRSServer_MapInstanceFind(abs_x, abs_z) != old_boat->instance )
    {
        if( player->pid < TORIRSSERVER_VESSEL_NAVIGATOR_MAX )
            old_boat->navigator_generation[player->pid] = 0;
        int varp = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP, "varp_torirs_map_instance_handle");
        if( varp >= 0 && ToriRSServer_Varp(player, varp) == old_boat->instance )
            ToriRSServer_WorldSetVarpOn(srv, player, varp, 0);
        player->sailing.aboard_slot = 0;
    }

    steps_clear(player);
    /* A teleport is how every path leaves a deck; whoever held the helm has
     * left it. Harmless when the destination is the same deck — ::helm
     * re-takes it in one command. */
    player->navigating_vessel = 0;
    player->navigating_vessel_serial = 0;
    player->level = level;
    player->x = abs_x;
    player->z = abs_z;
    player->dest_x = -1;
    player->dest_z = -1;
    /* The next PLAYER_INFO has to carry an absolute placement, and the scene
     * around the new tile has to be built before anything reads collision from
     * it — a teleport past the rebuild margin is the common case, not the edge
     * one, when the destination came off a world map click. */
    player->place_dirty = 1;
    maybe_rebuild(srv);
}

/* ------------------------------------------------------------------ */
/* Inbound dispatch                                                    */
/* ------------------------------------------------------------------ */

/*
 * One handler per packet, and a table naming them.
 *
 * This was a 240-line `switch` with half its bodies written inline, which made
 * `ToriRSServer_WorldHandle` the function every new packet had to be threaded
 * through and the monolith's single widest merge target. A table costs one line
 * per packet and puts each body somewhere with a name.
 *
 * Every handler takes `name` even when it does not need it, because the
 * numbered families (`OPHELD1..5`, `OPNPC1..5`, `IF_BUTTON1..10`) derive their
 * op index from it — one entry per opcode in the table, one handler for the
 * family.
 */

static void
handle_set_heading(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    /* Untrusted packets can name any byte and arrive after leaving a helm.
     * Neither malformed input nor a stale helm may redirect somebody's boat. */
    if( len != 1 || payload[0] >= 16 )
        return;
    struct ToriRSServerPlayer* player = srv->active_player;
    struct ToriRSServerVessel* vessel = player_helm_vessel(srv, player);
    if( !vessel ) vessel=player_crew_helm_vessel(srv,player);
    if( !vessel || ToriRSServer_VesselAtTile(srv, player->x, player->z) != vessel )
        return;
    ToriRSServer_VesselSetHeading(vessel, payload[0]);
}

static void
handle_move_gameclick(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_move(srv, payload, len, 0);
}

/* The minimap variant carries a 14-byte trailer the game click does not. */
static void
handle_move_minimapclick(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_move(srv, payload, len, 14);
}

static void
handle_opheld_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    /* INV_BUTTON<n> carries the same (obj, slot, component) triple as OPHELD.
     * Which of the two an inventory row produces depends on whether the menu
     * entry came from the objtype's ops or from the component's, and at rev 230
     * the gameframe's CS2 inventory script routes them through the component —
     * so both have to mean the same thing here or nothing is ever equipped. */
    int base = (name >= PKTOUT_NAME_INV_BUTTON1 && name <= PKTOUT_NAME_INV_BUTTON5)
                   ? PKTOUT_NAME_INV_BUTTON1
                   : PKTOUT_NAME_OPHELD1;

    handle_opheld(srv, name - base + 1, payload, len);
}

static void
handle_inv_buttond_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_inv_buttond(srv, payload, len);
}

static void
handle_opnpc_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    handle_opnpc(srv, name - PKTOUT_NAME_OPNPC1 + 1, payload, len);
}

static void
handle_oploc_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    handle_oploc(srv, name - PKTOUT_NAME_OPLOC1 + 1, payload, len);
}

static void
handle_opobj_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    handle_opobj(srv, name - PKTOUT_NAME_OPOBJ1 + 1, payload, len);
}

/* The four use-on packets. One name each — there is no op number to derive. */
static void
handle_opheldu_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_opheldu(srv, payload, len);
}

static void
handle_oplocu_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_oplocu(srv, payload, len);
}

static void
handle_opnpcu_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_opnpcu(srv, payload, len);
}

static void
handle_opobju_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_opobju(srv, payload, len);
}

/* The four targeted-cast packets, the `t` family. One name each, for the same
 * reason as the use-on four: a cast carries no op number. */
static void
handle_opheldt_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_opheldt(srv, payload, len);
}

static void
handle_oploct_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_oploct(srv, payload, len);
}

static void
handle_opnpct_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_opnpct(srv, payload, len);
}

static void
handle_opobjt_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_opobjt(srv, payload, len);
}

static void
handle_opplayeru_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_opplayeru(srv, payload, len);
}

static void
handle_opplayert_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_opplayert(srv, payload, len);
}

static void
handle_cheat_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    handle_cheat(srv, payload, len);
}

/*
 * Examine: OPNPC6 names an npc type, OPLOC6 a loc, and the text comes back
 * as MESSAGE_GAME 28 npc_examine / 29 loc_examine, as Jagex's does (RSProx
 * index 4563 [1374] `[opnpc6] id=mm_skeleton` -> `npc_examine "It looks just
 * a bit... underfed."`; 4558 [4366] `[oploc6_v2]` -> loc_examine). The text
 * is the record's (content's configs/osrs243/examine.{npc,loc}). A record with none
 * answers "It's a <name>." -- [divergence] ours, what this repo's client used
 * to print locally, for the ~59,000 locs no import covers.
 */
static void
handle_examine_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf in;
    char line[256];
    const char* desc = NULL;
    const char* thing = NULL;
    int32_t id;

    assert(name == PKTOUT_NAME_OPNPC6 || name == PKTOUT_NAME_OPLOC6);
    CANONICAL_BODY(len, 4);
    rsprot_buf_wrap_read(&in, (void*)payload, (size_t)len);
    id = rsprot_g4_1234(&in);
    if( !rsprot_buf_ok(&in) || id < 0 )
        return;
    if( name == PKTOUT_NAME_OPNPC6 )
    {
        const struct ToriRSServerNpcInfo* info = ToriRSServer_NpcInfo(id);

        desc = info->desc;
        thing = info->name;
    }
    else
    {
        desc = ToriRSServer_LocDesc(id);
        thing = ToriRSServer_LocName(id);
    }
    if( desc )
        snprintf(line, sizeof(line), "%s", desc);
    else
        snprintf(line, sizeof(line), "It's a %s.", thing && thing[0] ? thing : "mystery");
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- %s %d -> \"%s\"\n",
                name == PKTOUT_NAME_OPNPC6 ? "OPNPC6" : "OPLOC6", (int)id, line);
    ToriRSServer_SendMessageTyped(srv->active_player, name == PKTOUT_NAME_OPNPC6 ? 28 : 29, line);
}

/*
 * A boat hull's op (OPWORLDENTITY1..5: its world-entity index, which is this
 * server's vessel view) or its examine (OPWORLDENTITY6: its type), as Jagex's
 * client sends them (RSProx index 4128, rev 238: `opworldentity2 worldentity=
 * (index=1503 ...)`; `opworldentity6 worldentity=13` -> MESSAGE_GAME 47
 * "Pining for Plunder."). Replaces the `vesselop` cheat our client used to
 * speak. Jagex's examine texts are server data no cache carries: answered
 * "It's a boat." -- [divergence] ours, until the texts are recorded.
 */
static void
handle_opworldentity_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf in;
    int32_t value;

    assert(name >= PKTOUT_NAME_OPWORLDENTITY1);
    assert(name <= PKTOUT_NAME_OPWORLDENTITY6);
    rsprot_buf_wrap_read(&in, (void*)payload, (size_t)len);
    value = rsprot_g4_1234(&in);
    if( !rsprot_buf_ok(&in) || value < 0 )
        return;
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- OPWORLDENTITY%d %d\n",
                name - PKTOUT_NAME_OPWORLDENTITY1 + 1, (int)value);
    if( name == PKTOUT_NAME_OPWORLDENTITY6 )
    {
        ToriRSServer_SendMessageTyped(srv->active_player, 47, "It's a boat.");
        return;
    }
    vessel_op(srv, (int)value, name - PKTOUT_NAME_OPWORLDENTITY1);
}

/* The client sends the packed (interface << 16) | child uid at full width
 * (GameProtoRevTable.component_id_bytes); truncating it would make every
 * interface's component 5 look alike. */
static void
handle_resume_pausebutton(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf resume;
    int uid;

    (void)name;
    rsprot_buf_wrap_read(&resume, (void*)payload, (size_t)len);
    uid = rsprot_g4_1234(&resume);
    int sub = -1;
    if( len >= 6 )
    {
        sub = rsprot_g2_12(&resume);
        if( sub == 0xffff )
            sub = -1;
    }
    if( !rsprot_buf_ok(&resume) )
        return;
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- RESUME_PAUSEBUTTON %d:%d sub=%d\n", uid >> 16,
                uid & 0xffff, sub);

    /* Revision 239 sends a dynamic IF3 child as uid(parent) + sub.  Server
     * scripts consume the row through last_slot before p_pausebutton resumes,
     * exactly as the IF_BUTTON1 path does.  Portal Nexus rows are zero-based,
     * so preserve both their parent component and row zero explicitly. */
    {
        int nexus_main = ToriRSServer_ContentSymbol(
            TORIRSSERVER_PACK_COMPONENT, "telenexus_teleport:key_listeners");
        int nexus_extra = ToriRSServer_ContentSymbol(
            TORIRSSERVER_PACK_COMPONENT, "telenexus_teleport:extra_key_listeners");

        if( uid == nexus_main || uid == nexus_extra )
        {
            srv->active_player->last_com = uid;
            srv->active_player->last_slot = sub;
        }
        /* Row 0 is a row: the client sends 0xffff (-1 here) for "no sub"
         * (net_out_resume_pausebutton), so 0 is a real child -- tob_partylist's
         * Refresh and first row, tob_partydetails' Back. `sub > 0` left a
         * sub-0 press acting on whatever slot the previous press latched. */
        else if( sub >= 0 )
            srv->active_player->last_slot = sub;
    }
    if( ToriRSServer_ScriptsResumeButton(srv, uid) )
        return;

    /*
     * An unresolved resume is still a click, and content may own it.
     *
     * IF3 panels built by the cache's own clientscripts choose
     * RESUME_PAUSEBUTTON for rows they draw themselves — the Tombs of Amascut
     * party interface toggles an invocation by resuming a pause-button on a
     * child of `toa_partydetails:pausebuttons` whose SUB ID is the row, and no
     * server script is parked on it. Before this the packet decoded, matched no
     * parked script, and was dropped: the panel drew the raid level and could
     * not change it.
     *
     * `last_com`/`last_slot` are set first for the same reason the IF_BUTTON1
     * path sets them — the row is the whole message — and the world-map router
     * stays last, so nothing that used to reach it stops.
     */
    /*
     * The world-map router goes FIRST, and that order is a fix rather than a
     * preference: its close X is a component content also binds, so putting
     * content ahead of it swallowed the click and left the overlay mounted -
     * which is the exact defect the router was added to cure. `handle_if_button`
     * has resolved it in this same order since.
     */
    if( ToriRSServer_WorldMapHandleButton(srv, uid, 1) )
        return;
    if( if_button_refused_while_delayed(srv, uid, "RESUME_PAUSEBUTTON") )
        return;
    srv->active_player->last_com = uid;
    if( !ToriRSServer_ScriptsFallback(srv, TORIRSSERVER_FALLBACK_IF_BUTTON,
                                  ToriRSServer_ScriptsRunIfButton(srv, uid, 0)) )
        return;

    /*
     * IF3 onOp listeners may choose RESUME_PAUSEBUTTON even for a component
     * which is not currently parking a server script.  The rev-239 world-map
     * close X (595:38) and its escape target (595:4) do exactly that: the
     * packet arrived and decoded correctly, but treating a failed resume as a
     * terminal no-op left the overlay mounted forever.  Give the same
     * world-map router used by IF_BUTTON/IF_BUTTON1 the unresolved resume.
     */
    (void)ToriRSServer_WorldMapHandleButton(srv, uid, 1);
}

/*
 * A side-tab stone press is answered with `account_info_update` (2498),
 * (1, true, false), whatever the tab and whether it was already open: RSProx,
 * the Colosseum's 60 sessions, a 2498 on the press's tick or the next on all
 * but a handful of 1,047 presses on another tab and 70 on the same one
 * (the press's own tick jitters by one). The tabs switch on the client; this
 * is the server's only answer.
 *
 * Only while the Account panel (109) is mounted: it is that panel's refresh.
 * Tutorial Island takes the panel away until step 531, and its eleven presses
 * before the handover get none, its seven after it all do (RSProx index 4289,
 * [156]..[889] against [1051]..[1404]).
 */
static void
side_tab_press_answer(
    struct ToriRSServer* srv,
    int component)
{
    const char* com = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_COMPONENT, component);
    static const int argv[3] = { 1, 1, 0 };

    if( !com || strncmp(com, "toplevel", 8) != 0 || !strstr(com, ":stone") )
        return;
    if( !ToriRSServer_IfStateHasInterface(
            &srv->active_player->interfaces,
            ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "account")) )
        return;
    ToriRSServer_SendRunClientscriptMixed(srv->active_player, 2498, "i11", argv, NULL, 3);
}

static void
handle_if_button(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf button;
    int uid;

    (void)name;
    rsprot_buf_wrap_read(&button, (void*)payload, (size_t)len);
    uid = rsprot_g4_1234(&button);
    if( !rsprot_buf_ok(&button) )
        return;
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- IF_BUTTON %d:%d\n", uid >> 16, uid & 0xffff);
    side_tab_press_answer(srv, uid);

    /* rev 230 has no separate resume opcode in practice — a component the
     * server enabled with IF_SETEVENTS answers a click with IF_BUTTON, and
     * the server decides what it meant. Try it as a resume first; a click
     * that matches no registered button falls through, which is how sidebar
     * tabs (switched client-side on a varc) stay a no-op. */
    if( ToriRSServer_ScriptsResumeButton(srv, uid) )
        return;

    /* The world map's close buttons carry no cache op, so a click on the
     * red X arrives here rather than as IF_BUTTON1. */
    if( ToriRSServer_WorldMapHandleButton(srv, uid, 1) )
        return;
    if( if_button_refused_while_delayed(srv, uid, "IF_BUTTON") )
        return;

    /* Content bound to the component wins. The bank's router is what is left,
     * and it is a declared fallback now rather than "what happens otherwise":
     * it used to keep the bank's toggles working with no script pack at all,
     * which is precisely the second implementation this stopped being. */
    srv->active_player->last_com = uid;
    srv->active_player->last_slot = -1;
    /* Op 0 — this is the op-*less* click (events bit 0), not op 1. It has no
     * numbered trigger to try, so the lookup goes straight to `[if_button,…]`. */
    if( ToriRSServer_ScriptsFallback(srv, TORIRSSERVER_FALLBACK_IF_BUTTON,
                                 ToriRSServer_ScriptsRunIfButton(srv, uid, 0)) )
        ToriRSServer_BankHandleButton(srv, uid, -1, -1, 1);
}

/*
 * IF_BUTTON1..10: op N of an IF3 component (RSProt If3Button). Distinct from
 * IF_BUTTON above, which is the op-less plain click — an op-bearing widget like
 * the world map orb names which verb was picked, and the verb is the whole
 * message ("Floating World Map" and "Fullscreen World Map" are ops 2 and 3 of
 * the same component).
 */
void
handle_if_button_op(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf button;
    int uid;
    int sub;
    int op_num = name - PKTOUT_NAME_IF_BUTTON1 + 1;

    rsprot_buf_wrap_read(&button, (void*)payload, (size_t)len);
    uid = rsprot_g4_1234(&button);
    sub = (int16_t)rsprot_g2_12(&button);
    if( !rsprot_buf_ok(&button) )
        return;
    /* A click on the live gameframe's own component (a side stone on the Fixed
     * frame) reaches triggers on content's one spelling of it. */
    uid = ToriRSServer_CanonicalGameframeUid(srv->active_player, uid);
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- IF_BUTTON%d %d:%d sub=%d\n", op_num, uid >> 16,
                uid & 0xffff, sub);
    side_tab_press_answer(srv, uid);
    if( ToriRSServer_WorldMapHandleButton(srv, uid, op_num) )
        return;
    srv->active_player->last_com = uid;
    srv->active_player->last_slot = sub;
    srv->active_player->last_verb = op_num;
    ToriRSServer_TeleNexusStageClick(srv, uid, sub, op_num);

    /* The rev-239 Display dropdown has three rows, but WINDOW_STATUS does not:
     * the golden client writes 1 for fixed and 2 for either resizable layout
     * (Statics.method5862 -> method10079).  The dynamic IF op is therefore the
     * authoritative callback which distinguishes Classic from Modern.  Latch
     * it before content runs ~gameframe_set_mode, so the WINDOW_STATUS emitted
     * by its echoed clientscript cannot undo the selected resizable root. */
    if( op_num == 1 && sub >= 1 && sub <= 3 )
    {
        int layout_buttons = ToriRSServer_ContentSymbol(
            TORIRSSERVER_PACK_COMPONENT,
            "settings_side:display_dynamic_setting_1_buttons");
        if( layout_buttons > 0 && uid == layout_buttons )
        {
            srv->active_player->client_layout_mode = sub - 1;
            /* This row is authoritative and immediate; a choice still sitting
             * in the All Settings latch below is older and must not outrank
             * it on the WINDOW_STATUS that follows. */
            srv->active_player->settings_dropdown_choice = -1;
        }
    }

    /*
     * The same problem in the All Settings panel (interface 134), whose layout
     * row has one dropdown list shared with every other row on the page —
     * `settings:dropdown_buttons`, rebuilt per row by clientscript 9114 as
     * three dynamic children per choice with `Select` on the third. So the op
     * names the chosen INDEX and nothing else; whether the open dropdown was
     * the layout one is not on the wire.
     *
     * What settles it is WINDOW_STATUS: this client sends that packet from
     * exactly one place, the drain of a client-layout change (src/main.c), and
     * the All Settings layout row is the only thing in that panel which raises
     * it. So the index is only latched here, and handle_window_status is what
     * decides it meant a layout — every other dropdown selection latches a
     * value that the next selection overwrites and nothing ever reads.
     */
    if( op_num == 1 && sub >= 2 && (sub - 2) % 3 == 0 )
    {
        int dropdown = ToriRSServer_ContentSymbol(
            TORIRSSERVER_PACK_COMPONENT, "settings:dropdown_buttons");
        if( dropdown > 0 && uid == dropdown )
            srv->active_player->settings_dropdown_choice = (sub - 2) / 3;
    }
    /*
     * Latch first, then resume — same order as LostCity's IfButtonHandler.
     * Choice menus (`~p_choice*`) park on p_pausebutton with chatmenu:options
     * registered; the row is the sub-id in last_slot. Without the resume here,
     * IF_BUTTON1 alone would set last_slot and leave the script parked, so a
     * later resume with last_slot still 0 would always take p_choice's last
     * option (Leela's "escape equipment" line, and every other final else).
     *
     * Sub 0 is the chatmenu title (and other non-row children share the armed
     * range). Resuming those made every ~p_choice* take its last option.
     * Leave the script parked; content also re-opens on last_slot outside 1..N.
     * sub < 0 means a static component (no dynamic child) — continue prompts.
     *
     * Only the chatmenu numbers its rows from 1. A list whose rows start at 0
     * -- interface 187's menu (spirit trees, Xeric's talisman), the Portal
     * Nexus teleport list -- answers row 0 with sub 0, and a skip for every
     * registered button left its first row dead on the client.
     */
    if( sub == 0 &&
        uid == ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "chatmenu:options") )
    {
        struct ToriRSServerPlayer* player = srv->active_player;
        for( int i = 0; i < player->resume_button_count; i++ )
        {
            if( player->resume_buttons[i] == uid )
                return;
        }
    }
    if( ToriRSServer_ScriptsResumeButton(srv, uid) )
        return;
    if( if_button_refused_while_delayed(srv, uid, "IF_BUTTONN") )
        return;
    /*
     * The component uid is the trigger's subject; an interface button has
     * neither a category nor an npc. `sub` reaches content through last_slot,
     * which is where a RuneScript trigger reads it.
     *
     * The op index does not, and cannot: there is no `last_verb` command in
     * the reference and none here either, so `player->last_verb` is written
     * and read by nothing. The op index reaches content as the *trigger* —
     * `[if_button2,stats:attack]` — which is the shape the reference uses for
     * the other half of this packet family (INV_BUTTON1..5, and see
     * ClientGameProt.ts:71 on what that family is called at this revision).
     *
     * (uid, sub, obj, op) — the bank fallback needs the sub id, which is which
     * of the 1,220 dynamic children was clicked.
     */
    if( ToriRSServer_ScriptsFallback(srv, TORIRSSERVER_FALLBACK_IF_BUTTON,
                                 ToriRSServer_ScriptsRunIfButton(srv, uid, op_num)) )
        ToriRSServer_BankHandleButton(srv, uid, sub, -1, op_num);
}

/**
 * Revision 239 keeps all IF3 ops in two packets. Decode them here, while every
 * field is still present, then enter the established 230 handlers.
 *
 * The packet has no context-free "held operation" bit: an object id is also
 * present for ordinary component rows such as the bank's Withdraw and Deposit
 * verbs.  Only the named backpack component maps this modern packet back to
 * the classic OPHELD family.  Every other component retains its IF_BUTTONN
 * trigger so content receives its authored action.  IF_SUBOP's last byte is
 * latched before dispatch so selecting a submenu entry is no longer
 * indistinguishable from selecting its parent.
 */
static void
handle_if_buttonx_packet(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct WireIfButton button;
    struct ToriRSServerPlayer* player = srv->active_player;
    int has_subop = name == PKTOUT_NAME_IF_SUBOP;
    int held_op = 0;

    if( !wire_if_button_read_body(payload, len, has_subop, &button) )
        return;
    /* `last_subop` is the entry as the obj record numbers it, 1-based
     * (`subaction=<op>,<n>,<name>`), which is what every content reader
     * compares it with (giantsoul_amulet.rs2, xeric_talisman.rs2, ...). The
     * wire byte is 0-based: RSProx index 4286 [427], a ring of dueling's Rub
     * `subop=1`, landed at Castle Wars, its `subaction=4,2`. */
    player->last_subop = has_subop ? button.subop + 1 : -1;
    if( srv->verbose )
        fprintf(stderr,
                "torirsserver: <- %s %d:%d sub=%d obj=%d op=%d subop=%d\n",
                has_subop ? "IF_SUBOP" : "IF_BUTTONX",
                (button.component_id >> 16) & 0xffff,
                button.component_id & 0xffff,
                button.sub,
                button.object_id,
                button.op,
                button.subop);

    /* A worn component is an inventory-button surface regardless of the item
     * field. The official client normally emits the no-item sentinel for the
     * static leaf, but the component is the durable address and is what
     * selects content's [inv_buttonN,wornitems:slotN] binding. Routing only
     * the sentinel variant made the C client's item-backed leaf click fall
     * through as IF_BUTTONN, where no Remove binding exists. */
    /* A worn slot's op and a backpack cell's op are rev 239's INV_BUTTON and
     * OPHELD, which LostCity refuses outright while delayed
     * (InvButtonHandler.ts:14, OpHeldHandler.ts:16): an unequip inside another
     * script's p_delay used to run. A plain widget op goes on to
     * handle_if_button_op, whose content dispatch asks the same question. */
    if( (ToriRSServer_EquipmentWornSlot(button.component_id) >= 0 ||
         button.component_id == ToriRSServer_Ids()->com_inventory_items) &&
        if_button_refused_while_delayed(srv, button.component_id,
                                        has_subop ? "IF_SUBOP" : "IF_BUTTONX") )
        return;

    if( ToriRSServer_EquipmentWornSlot(button.component_id) >= 0 )
    {
        handle_worn_inv_button(srv, button.component_id, button.op);
        return;
    }

    if( button.component_id == ToriRSServer_Ids()->com_inventory_items )
        held_op = wire_if_button_backpack_op(&button);

    if( held_op )
    {
        uint8_t held[10];
        struct RsprotBuf out;

        rsprot_buf_wrap(&out, held, sizeof(held));
        wire_in_held(&out, button.object_id, button.sub, button.component_id);
        handle_opheld(srv, held_op, held, (int)out.wpos);
        return;
    }

    {
        uint8_t component_op[6];
        struct RsprotBuf out;

        /* Preserve the row's object even though old IF_BUTTON payloads have no
         * object field. This is diagnostic/state parity; the numbered trigger
         * is still selected by op. */
        player->last_item = button.object_id == WIRE_IF_OBJ_NONE
                                ? -1
                                : button.object_id;
        rsprot_buf_wrap(&out, component_op, sizeof(component_op));
        rsprot_p4_1234(&out, button.component_id);
        rsprot_p2_12(&out, button.sub);
        handle_if_button_op(srv, PKTOUT_NAME_IF_BUTTON1 + (button.op - 1),
                            component_op, (int)out.wpos);
    }
}

/*
 * IF_SCRIPT_TRIGGER routes whose typed values reach content as
 * `last_trigger_int(n)` (gen_opcode_meta.py LAST_TRIGGER_INT).
 *
 * The packet does not carry its signature: the crc names the clientscript
 * call site, and the signature is that call site's literal. So each route is
 * the component the clientscript names, the crc it sends and the signature it
 * declares, copied from the script; a trigger matching none of them is left
 * to the routes below, never decoded by guess.
 *
 * The trigger enters `[if_button1,<component>]` with the child in `last_slot`
 * -- the way the sailing and skill-guide routes reach content -- so a script
 * is bound to the component like any other button, and if_close / the
 * delayed-player refusal behave as they do for a click.
 */
struct IfScriptTriggerRoute
{
    const char* component;
    int32_t crc;
    const char* signature;
};

static const struct IfScriptTriggerRoute IF_SCRIPT_TRIGGER_ROUTES[] = {
    /* The jigsaw (interface 922): a piece dropped
     * (torirs_jigsaw_piece_drop.cs2) or turned (torirs_jigsaw_piece_rot.cs2)
     * reports piece, x, y and rotation, the piece also being the child.
     * Scrambled!'s Humphrey Dumphrey is the cache's one puzzle (dbrow
     * jigsaw_scrambled). */
    { "jigsaw:pieces", WIRE_JIGSAW_TRIGGER_CRC, "iiii" },
    /* The Audio tab's four sliders (interface 116). Released, or crossing
     * zero, the drag scripts 9232/9238/9244/9250 report the new volume --
     * this is how the account learns it, and why it survives a relog. */
    { "settings_side:master_slider_bobble", INT32_C(-1213750982), "i" },
    { "settings_side:music_slider_bobble", INT32_C(406545006), "i" },
    { "settings_side:sound_slider_bobble", INT32_C(-1069744872), "i" },
    { "settings_side:areasounds_slider_bobble", INT32_C(-1801605717), "i" },
    /* NPC Contact (interface 75): a click on one of the contact cells clientscript 2094 builds
     * runs script 9732 (lunar_contact_npc_op), which reports the contact id and the
     * contract-op flag. */
    { "lunar_contact_npc:scrolllayer", INT32_C(1563533850), "ii" },
    /* The omnishop (interface 819), rev 242: its list ops and buy buttons
     * reach the server only as these three triggers (index 4474 [231] arms
     * all three with IF_SCRIPT_TRIGGER). omnishop_main_trigger_item_op (9769)
     * reports shop, stock slot, quantity; omnishop_main_item_op_trigger
     * (9770) the obj to examine; torirs_omnishop_info (7147) shop and slot
     * when it has no info to draw. */
    { "omnishop_main:trigger_buy", INT32_C(407137374), "iii" },
    { "omnishop_main:trigger_examine", INT32_C(-958173255), "i" },
    { "omnishop_main:trigger_request_info", INT32_C(1754529215), "ii" },
};

/* Returns 1 when the trigger was one of IF_SCRIPT_TRIGGER_ROUTES (consumed,
 * dispatched or a malformed tail dropped), 0 when it is not one of them. */
static int
if_script_trigger_typed_route(
    struct ToriRSServer* srv,
    const uint8_t* payload,
    int len,
    const struct WireIfScriptTrigger* head)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    assert(player);
    assert(head);
    for( size_t r = 0; r < sizeof(IF_SCRIPT_TRIGGER_ROUTES) / sizeof(IF_SCRIPT_TRIGGER_ROUTES[0]);
         r++ )
    {
        const struct IfScriptTriggerRoute* route = &IF_SCRIPT_TRIGGER_ROUTES[r];
        struct WireIfScriptTrigger trigger;
        int component = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, route->component);
        int count = (int)strlen(route->signature);
        uint8_t component_op[6];
        struct RsprotBuf out;

        assert(count <= TORIRSSERVER_TRIGGER_INT_MAX);
        if( component < 0 || head->component_id != component || head->crc != route->crc )
            continue;
        /* Wire input: a tail that does not decode to the route's signature is
         * a malformed packet, dropped as every other undecodable packet is. */
        if( !wire_if_script_trigger_decode(payload, len, route->signature, &trigger) )
            return 1;
        for( int i = 0; i < count; i++ )
        {
            assert(trigger.values[i].kind == WIRE_IF_SCRIPT_INT);
            player->last_trigger_ints[i] = trigger.values[i].as.integer;
        }
        player->last_trigger_int_count = count;
        player->last_item = -1;
        player->last_subop = -1;
        rsprot_buf_wrap(&out, component_op, sizeof(component_op));
        rsprot_p4_1234(&out, trigger.component_id);
        rsprot_p2_12(&out, trigger.child);
        handle_if_button_op(srv, PKTOUT_NAME_IF_BUTTON1, component_op, (int)out.wpos);
        /* The values belong to this dispatch only: a script that suspends and
         * reads them after, or the next unrelated trigger, finds none. */
        player->last_trigger_int_count = 0;
        return 1;
    }
    return 0;
}

/* IF_TRIGGEROPLOCAL's signature is selected by crc and is not on the wire.
 * The server-side consumers are clientscript 9189's skill-guide View-journal
 * bridge (`"i"`), sailing customisation's facility click (`"ii"`) and the
 * typed routes above. Unknown CRCs remain losslessly decoded and logged, but
 * are not guessed into a RuneScript argument list. */
static void
handle_if_script_trigger(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct WireIfScriptTrigger trigger;
    int skill_guide_trigger = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_COMPONENT, "skill_guide_v2:quest_journal_button_trigger");

    (void)name;
    if( !wire_if_script_trigger_decode(payload, len, NULL, &trigger) )
        return;
    if( srv->verbose )
        fprintf(stderr,
                "torirsserver: <- IF_SCRIPT_TRIGGER crc=%d com=%d:%d child=%d obj=%d "
                "typed=%d byte(s)\n",
                trigger.crc,
                (trigger.component_id >> 16) & 0xffff,
                trigger.component_id & 0xffff,
                trigger.child,
                trigger.object_id,
                trigger.typed_len);

    if( if_script_trigger_typed_route(srv, payload, len, &trigger) )
        return;

    /* Native sailing customisation (CS2 8834): the clicked UI row and the
     * selected facility DBROW are different values. Preserve both. */
    int custom_trigger = ToriRSServer_ContentSymbol(
        TORIRSSERVER_PACK_COMPONENT, "sailing_customisation:facility_click_layer");
    if( custom_trigger >= 0 && trigger.component_id == custom_trigger &&
        trigger.crc == INT32_C(-852562543) )
    {
        if( !wire_if_script_trigger_decode(payload, len, "ii", &trigger) )
            return;
        uint8_t component_op[6];
        struct RsprotBuf out;
        srv->active_player->last_item = trigger.values[0].as.integer;
        srv->active_player->last_subop = trigger.values[1].as.integer;
        rsprot_buf_wrap(&out, component_op, sizeof(component_op));
        rsprot_p4_1234(&out, trigger.component_id);
        rsprot_p2_12(&out, trigger.child);
        handle_if_button_op(srv, PKTOUT_NAME_IF_BUTTON1, component_op, (int)out.wpos);
        return;
    }

    {
        uint8_t component_op[6];
        struct RsprotBuf out;
        int32_t sub;
        int32_t object_id;

        if( skill_guide_trigger < 0 ||
            !wire_if_script_trigger_skill_guide_sub(
                payload, len, skill_guide_trigger, &sub, &object_id) )
            return;

        srv->active_player->last_item =
            object_id == WIRE_IF_OBJ_NONE ? -1 : object_id;
        srv->active_player->last_subop = -1;
        rsprot_buf_wrap(&out, component_op, sizeof(component_op));
        rsprot_p4_1234(&out, trigger.component_id);
        rsprot_p2_12(&out, sub);
        handle_if_button_op(srv, PKTOUT_NAME_IF_BUTTON1,
                            component_op, (int)out.wpos);
    }
}

static void
handle_click_world_map(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf click;
    int packed;

    (void)name;
    rsprot_buf_wrap_read(&click, (void*)payload, (size_t)len);
    packed = rsprot_g4_1234(&click);
    if( !rsprot_buf_ok(&click) )
        return;
    ToriRSServer_WorldMapClick(srv, (packed >> 28) & 0x3, (packed >> 14) & 0x3fff,
                           packed & 0x3fff);
}

static void
close_chat_modal(struct ToriRSServer* srv);

/*
 * Remember what is mounted in the gameframe's two modal slots.
 *
 * Called from the IF_OPENSUB / IF_CLOSESUB encoders rather than from each
 * opener, so it cannot drift: every mount the server makes goes through those
 * two functions, including the ones content scripts drive through
 * `if_openmain`. `group` is 0 for a close.
 */
void
ToriRSServer_NoteModalMount(
    struct ToriRSServer* srv,
    int uid,
    int group)
{
    struct ToriRSServerPlayer* player;

    assert(srv);
    if( !srv->active_player )
        return;
    player = srv->active_player;

    /* Compare against the live top's slots (bound by if_opentop), not the
     * stretch-only ids table — after a Display remount those diverge. */
    if( uid == ToriRSServer_PlayerMainmodal(player) )
    {
        player->mainmodal_group = group;
        /*
         * A main modal takes the chatbox dialogue down with it: the
         * reference's `Player.openMainModal` closes an open chat modal first,
         * and Jagex does too -- a shop opened from a dialogue answer sends
         * IF_CLOSESUB chatbox:chatmodal on the shop's own tick (RSProx index
         * 4433 [1139], the Candle Shop after chat_right's continue). Without
         * it the conversation that opened a shop or a bank stayed on screen
         * over it, because a parked script that finishes with a main modal up
         * leaves the chatbox alone (run_or_park, `Player.executeScript`).
         */
        if( group > 0 && player->chatmodal_group > 0 )
            close_chat_modal(srv);
    }
    else if( uid == ToriRSServer_PlayerSidemodal(player) )
        player->sidemodal_group = group;
    else if( uid == ToriRSServer_Ids()->com_chatbox_modal )
        player->chatmodal_group = group;
    else if( uid == ToriRSServer_Ids()->com_toplevel_display_displaymodal )
        player->displaymodal_group = group;
    else if( uid == ToriRSServer_Ids()->com_gameframe_floater )
    {
        /* World map is also opened by content (quest overview's Show on Map),
         * not solely by the minimap-orb router. Keep the generic mount state
         * in sync so its close button and periodic tile sender behave alike. */
        int const open = group == ToriRSServer_Ids()->iface_worldmap;

        if( open && !player->worldmap_open )
            player->worldmap_opened_tick = srv->tick;
        player->worldmap_open = open;
    }
}

/*
 * Take the chatbox dialogue off the screen.
 *
 * The mirror of `if_openchat` (torirs_server_scripts.c), and like it, one packet:
 * unmounting `chatbox:chatmodal` is what the client's own on_sub_change hook
 * watches, and script908 is what re-shows the chat scrollback behind it.
 */
void
ToriRSServer_MessageboxUnbind(struct ToriRSServerPlayer* player)
{
    static const char* const k_zero[1] = { "0" };

    assert(player);
    if( player->chatmodal_group <= 0 ||
        player->chatmodal_group != ToriRSServer_Ids()->iface_messagebox )
        return;
    ToriRSServer_SendRunClientscriptMixed(
        player, TORIRSSERVER_CLIENTSCRIPT_MESSAGEBOX_BIND_ACTIONS, "s", NULL, k_zero, 1);
}

static void
close_chat_modal(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    if( player->chatmodal_group <= 0 )
        return;
    /* A continue click on a messagebox: the unbind, then the close (RSProx
     * index 4646 [798], [806], [4093]). */
    ToriRSServer_MessageboxUnbind(player);
    ToriRSServer_SendIfClosesub(srv->active_player, ToriRSServer_Ids()->com_chatbox_modal);
    player->resume_button_count = 0;
}

void
ToriRSServer_WorldCloseModal(struct ToriRSServer* srv)
{
    ToriRSServer_WorldCloseModalEx(srv, 1);
}

void
ToriRSServer_WorldCloseModalEx(
    struct ToriRSServer* srv,
    int clear_weak_queue)
{
    struct ToriRSServerPlayer* player;
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();
    int main_group;
    int side_group;
    int bank_was_open;
    int abort_dialog;

    assert(srv);
    if( !srv->active_player )
        return;
    player = srv->active_player;

    /* Escape is also the user's early-exit control for a remote map view.
     * Restore before unmounting so the next client-out phase cannot emit
     * scene-local state against the temporary WorldView. */
    if( player->remote_view_active )
        ToriRSServer_WorldRemoteViewEnd(player);

    /*
     * The weak queue dies with the modal, and that is the only thing that
     * distinguishes a weak entry from a normal one — without it `weakqueue`
     * would be a synonym content could not tell apart. `Player.closeModal`
     * clears it first, before the early return below, so a close with nothing
     * mounted still discards it.
     */
    if( clear_weak_queue )
        ToriRSServer_ScriptsClearWeakQueue(player);

    /* TRIGGER_ONDIALOGABORT is not a generic close notification. It runs only
     * when server action interrupts a script whose continuation is parked on
     * dialogue UI, and it must reach the golden client's CS2 listeners before
     * either the state or its mounted component is released. A dialogue that
     * completed normally has already left active_script and sends nothing. */
    abort_dialog =
        player->active_script &&
        (player->active_script->execution == SSVM_PAUSEBUTTON ||
         player->active_script->execution == SSVM_COUNTDIALOG ||
         player->active_script->execution == SSVM_NAMEDIALOG);
    if( abort_dialog )
        ToriRSServer_SendTriggerOndialogabort(player);

    /*
     * The parked script goes first, and unconditionally.
     *
     * `chatmodal_group` says an interface is mounted; the parked script is the
     * conversation itself, and the two can come apart — a `p_countdialog` waits
     * with no chat mount of its own. Ending the wait is what actually frees the
     * player's one script slot, so it must not be conditional on the mount.
     */
    ToriRSServer_ScriptsCloseDialogue(srv);
    close_chat_modal(srv);

    main_group = player->mainmodal_group;
    side_group = player->sidemodal_group;
    if( main_group <= 0 && side_group <= 0 )
        return;

    /*
     * `[if_close]` is a notification, not a handler — and it was written here as
     * a handler.
     *
     * The reference is unambiguous (`Player.closeModal`): it runs the close
     * trigger *and then* clears `modalMain` and unmounts, in that order, with no
     * branch between them. Nothing content can do prevents an interface the
     * player closed from closing. This site read `if( ran ) return;` instead,
     * which made the tree's two `[if_close]` scripts — both of which only
     * `inv_stoptransmit` — suppress the unmount they had no opinion about, so
     * walking away from an open bank sent no IF_CLOSESUB and left it on screen.
     * That is exactly the failure mode of a fallback that should never have been
     * one, which is why it is not in `enum ToriRSServerFallback`.
     *
     * And underneath that, the reason nobody had noticed: **the subject is the
     * interface, not a component in it.** This asked with
     * `TORIRSSERVER_COM(main_group, 0)` — 12 << 16 for the bank — while the compiler
     * keys `[if_close,bankmain]` on the bare interface id 12
     * (`[if_button,bankmain:note_graphic]` is the one that keys on a packed uid,
     * because *that* subject names a child). The two never met, so no
     * `[if_close]` in this tree had ever run, and the suppression above was
     * therefore invisible: it could only fire on a script that could not be
     * found. The only cost so far was the server transmitting to a screen the
     * player had closed.
     */
    bank_was_open = main_group > 0 && player->bank.open;
    /* An if_close from inside an [if_close] trigger is the same close: the
     * outer call unmounts, so the inner one runs no trigger of its own. */
    int run_triggers = !player->closing_modal;
    player->closing_modal = 1;
    if( main_group > 0 && run_triggers )
        ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_IF_CLOSE, main_group, -1, -1);

    /* One screen keeps state of its own beyond the mount — the bank, which has
     * containers and a reorganise — so it closes through its own function.
     * Anything else is just a mount, and dropping it is the whole of closing
     * it: the equipment screen's repaint is gated on `mainmodal_group`, which
     * the closesub below already clears.
     *
     * Read before the trigger, because `[label,closebank]`'s own
     * `inv_stoptransmit(bankmain:scrollbar)` clears the flag — and
     * `ToriRSServer_BankClose` returns early on a bank it thinks is already shut,
     * which would swallow the unmount a second way. */
    if( main_group > 0 && bank_was_open )
    {
        player->bank.open = 1;
        ToriRSServer_BankClose(srv);
    }
    else if( main_group > 0 )
    {
        ToriRSServer_SendIfClosesub(srv->active_player, ids->com_gameframe_mainmodal);
    }

    /* House options (370) is mounted by the settings tab into sidemodal with
     * no mainmodal at all. CLOSE_MODAL carries no component id: the golden
     * client merely reports that CS2 executed `if_close`, so the server must
     * release every modal slot it owns. The old mainmodal early-return made a
     * side-only mount immortal on the server; the next house-button click then
     * found it already mounted and could not reopen it. Keep the group captured
     * above because closing mainmodal may update the tracked mount table. */
    if( side_group > 0 )
    {
        if( run_triggers )
            ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_IF_CLOSE, side_group, -1, -1);
        ToriRSServer_SendIfClosesub(srv->active_player, ids->com_gameframe_sidemodal);
    }
    if( run_triggers )
        player->closing_modal = 0;
}

void
ToriRSServer_WorldClearPendingAction(struct ToriRSServer* srv)
{
    ToriRSServer_CombatStopPlayer(srv);
    ToriRSServer_WorldCloseModal(srv);
}

/*
 * The player pressed Escape, or clicked a component whose CS2 called
 * `if_close`. The client has already torn its own copy down; the server has to
 * agree, or the next open finds the interface still marked open and sends
 * nothing.
 */
static void
handle_close_modal(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)name;
    (void)payload;
    (void)len;

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- CLOSE_MODAL (main=%d side=%d chat=%d)\n",
                srv->active_player->mainmodal_group, srv->active_player->sidemodal_group,
                srv->active_player->chatmodal_group);
    ToriRSServer_WorldCloseModal(srv);
}

/*
 * IDK_SAVEDESIGN: the classic character design's Accept (OS1's interface
 * 269), which designs the character in the client and sends the result.
 * What a design is allowed to be and what accepting it does (close the panel,
 * the tutorial's next step) is content's: `[proc,idk_savedesign]` gets the
 * gender, the seven kits (255 none) and the five colours, and writes them with
 * setgender / setidkit / setidkcolour.
 */
static void
handle_idk_savedesign(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    int32_t args[13];

    (void)name;
    if( len != 13 )
    {
        fprintf(stderr, "torirsserver: IDK_SAVEDESIGN of %d bytes dropped (want 13)\n", len);
        return;
    }
    assert(payload);
    /* Gender and colours are unsigned; the seven kits are SIGNED bytes: a
     * part the body has none of (a female design's jaw) is -1, the scripts'
     * null idkit, and arrives as 255. */
    for( int i = 0; i < 13; i++ )
        args[i] = (i >= 1 && i <= 7) ? (int32_t)(int8_t)payload[i] : (int32_t)payload[i];
    ToriRSServer_ScriptsRunProc(srv, "[proc,idk_savedesign]", args, 13);
}

/* Framed and named so revision telemetry can distinguish a healthy idle
 * heartbeat from an unknown opcode; it intentionally mutates no world state. */
static void
handle_idle_timer(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    (void)srv;
    (void)name;
    (void)payload;
    (void)len;
}

/*
 * IDLE: the client's own idle logout (deob client.java:9616 -- mouse and
 * keyboard idle past `field983` cycles; it has opened its 250-cycle logout
 * window, and asks again every 500 cycles while the player stays away). The
 * reference's `requestIdleLogout`: the logout phase answers it once nothing
 * prevents it, silently, and the client is told `kicked` (RSProx index
 * 43xx-47xx: `logout_withreason reason=kicked` ~500 ticks after the last input).
 */
static void
handle_idle_logout(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    (void)name;
    (void)payload;
    (void)len;
    assert(player);
    if( !player->request_idle_logout && !player->logging_out )
        fprintf(stderr, "torirsserver: %s idle (the client's IDLE); asking to log out (pid %d)\n",
                player->display_name, player->pid);
    player->request_idle_logout = 1;
    player->logout_reason = TORIRSSERVER_LOGOUT_KICKED;
}

/*
 * Revision 239 does not apply packets queued behind REBUILD_NORMAL until its
 * asynchronous WorldView load has finished. The authoritative client reports
 * that exact transition with MAP_BUILD_COMPLETE. Treating it as an idle packet
 * made the server race PLAYER_INFO, IF_OPENTOP and every login setevents packet
 * against a scene which did not exist yet.
 *
 * A second rebuild may become necessary while the first one is loading (for
 * example this player walks over their own window's margin, or their map
 * instance rebuilds under them). In that case
 * acknowledge the old scene by sending the new rebuild and wait for a second
 * completion; state for the login burst still must not escape between them.
 */
static void
handle_map_build_complete(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    (void)name;
    (void)payload;
    (void)len;
    if( !player )
        return;
    if( srv->verbose )
        fprintf(stderr,
                "torirsserver: <- MAP_BUILD_COMPLETE login_pending=%d scene_pending=%d "
                "rebuild_pending=%d\n",
                player->login_scene_pending, player->rebuild_scene_pending,
                player->rebuild_pending);
    if( !player->login_scene_pending && !player->rebuild_scene_pending )
        return;

    if( player->rebuild_pending )
    {
        if( srv->verbose )
            fprintf(stderr,
                    "torirsserver: login scene changed while loading; sending replacement "
                    "rebuild and retaining barrier\n");
        ToriRSServer_SendRebuild(player);
        player->rebuild_pending = 0;
        return;
    }

    if( player->rebuild_scene_pending )
    {
        player->rebuild_scene_pending = 0;
        if( srv->verbose )
            fprintf(stderr,
                    "torirsserver: rebuilt scene barrier complete; resuming player queues\n");
        return;
    }

    player->login_scene_pending = 0;
    if( player->resume_burst )
    {
        player->resume_burst = 0;
        if( srv->verbose )
            fprintf(stderr,
                    "torirsserver: re-attach scene barrier complete; sending the resync\n");
        world_resume_finish(player);
        return;
    }
    if( srv->verbose )
        fprintf(stderr,
                "torirsserver: login scene barrier complete; sending player/UI/state burst\n");
    ToriRSServer_WorldLoginFinish(player);
}

/* The number a p_countdialog collected — "Withdraw-X". */
static void
handle_resume_countdialog(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf count;
    int32_t value;

    (void)name;
    rsprot_buf_wrap_read(&count, (void*)payload, (size_t)len);
    value = rsprot_g4_1234(&count);
    if( !rsprot_buf_ok(&count) )
        return;
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- RESUME_P_COUNTDIALOG %d\n", (int)value);
    srv->active_player->last_int = value;
    /* A parked script owns the answer if there is one; only when nothing is
     * waiting does the engine's own pending "-X" row get it. */
    if( !ToriRSServer_ScriptsResumeCountdialog(srv, value) )
        ToriRSServer_BankResumeCountdialog(srv, (int)value);
}

/* These callbacks exist as separate prots at 239. Name replies release only a
 * NAMEDIALOG wait; string-dialog replies remain decoded and logged without
 * being mis-delivered to a different wait kind. */
static void
handle_resume_textdialog(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct WireByteString text;

    if( !wire_resume_text_decode(payload, len, &text) )
        return;
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- %s \"%.*s\"\n",
                name == PKTOUT_NAME_RESUME_P_NAMEDIALOG
                    ? "RESUME_P_NAMEDIALOG"
                    : "RESUME_P_STRINGDIALOG",
                text.len, (const char*)text.bytes);
    if( name == PKTOUT_NAME_RESUME_P_NAMEDIALOG )
        ToriRSServer_ScriptsResumeNamedialog(srv, text.bytes, text.len);
    /* A string prompt the script opened itself (clientscript 110,
     * meslayer_mode9: The Garden of Death's "Enter a possible translation",
     * RSProx index 4427 [1484..1496]) is answered with this packet; it
     * releases the script's p_namedialog_wait like a name. */
    else if( !ToriRSServer_ScriptsResumeNamedialog(srv, text.bytes, text.len) )
    {
        /* Otherwise nothing waits for it: Tutorial Island's name box sends
         * its text unasked, ahead of the click that reads it (RSProx index
         * 4289 [18]), so it is kept for `last_string`. */
        int len = text.len < TORIRSSERVER_RESUME_STRING_MAX - 1 ? text.len
                                                                : TORIRSSERVER_RESUME_STRING_MAX - 1;

        memcpy(srv->active_player->resume_string, text.bytes, (size_t)len);
        srv->active_player->resume_string[len] = '\0';
    }
}

static void
handle_resume_countdialog_long(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    int64_t value;

    (void)name;
    if( !wire_resume_count_long_decode(payload, len, &value) )
        return;
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- RESUME_P_COUNTDIALOG_LONG %lld\n",
                (long long)value);
    /* SSVM's declared last_int is int32. Values it can represent answer the
     * same COUNTDIALOG wait; larger values stay decoded and logged rather than
     * wrapping into a different number. */
    if( value >= INT32_MIN && value <= INT32_MAX )
    {
        srv->active_player->last_int = (int32_t)value;
        if( !ToriRSServer_ScriptsResumeCountdialog(srv, (int32_t)value) )
            ToriRSServer_BankResumeCountdialog(srv, (int)value);
    }
}

static void
handle_resume_objdialog(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    int32_t object_id;

    (void)name;
    if( !wire_resume_object_read_body(payload, len, &object_id) )
        return;
    /* The item search answers a script that opened it itself (clientscript
     * meslayer_mode14, the Grand Exchange's "What would you like to buy?",
     * RSProx index 4426 [84..90]) and waits with `p_countdialog_noprompt`:
     * the chosen obj lands in last_item and last_int, and releases it. */
    srv->active_player->last_item = object_id;
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- RESUME_P_OBJDIALOG obj=%d\n", object_id);
    srv->active_player->last_int = object_id;
    ToriRSServer_ScriptsResumeCountdialog(srv, object_id);
}

/* ------------------------------------------------------------------ */
/* Social — friends, ignore, private chat                              */
/* ------------------------------------------------------------------ */

/*
 * The wire half of docs/FRIENDS_PRIVATE_CHAT.md. The *rules* are all in
 * torirs_server_friends.c (the roster, `isVisibleTo`, the caps, the pm ids); nothing
 * below decides anything, it only reads packets and writes packets.
 *
 * The shape is LostCity's, and the correspondence is one-to-one:
 *
 *   FriendListAddHandler.ts &c  -> the four mutation handlers here
 *   FriendServer.broadcastWorldToFollowers -> social_broadcast_to_followers
 *   FriendServer.sendPlayerWorldUpdate     -> social_send_world_update
 *   FriendServer.sendFriendsListToPlayer   -> ToriRSServer_WorldSocialLogin
 *
 * The one structural difference is the delivery step. The reference looks a
 * player up through `socketByWorld[world]` because the friend server is a
 * separate process serving many worlds; here "who is online" is a scan of this
 * world's own player pool. That is not a shortcut, it is the whole of what
 * §5.2(3) says is deliberately not ported — but it has a consequence worth
 * naming: the friend *roster* is process-scoped and outlives a session, while
 * *delivery* is world-scoped, so a name can be "online" to the roster and have
 * no player slot to send to. Every send below therefore tolerates a NULL
 * player, and none treats it as an error.
 */

/** The online player behind a base-37 name, or NULL. */
static struct ToriRSServerPlayer*
social_player_by_name37(
    struct ToriRSServer* srv,
    int64_t name37)
{
    if( name37 == 0 )
        return NULL;
    for( int i = 0; i < srv->player_count; i++ )
    {
        struct ToriRSServerPlayer* p = &srv->players[i];

        if( p->active && p->name37 == name37 )
            return p;
    }
    return NULL;
}

/*
 * Tell `viewer` where `other` is — the reference's `sendPlayerWorldUpdate`.
 *
 * The world byte is `isVisibleTo(viewer, other) ? world(other) : 0`, which is
 * the reference's expression verbatim. The service already folds that pair into
 * `ToriRSServer_FriendsGet`; this is the same rule for a name that may not be in
 * the viewer's list yet (the moment right after a FRIENDLIST_ADD).
 */
static void
social_send_world_update(
    struct ToriRSServer* srv,
    int64_t viewer37,
    int64_t other37)
{
    struct ToriRSServerPlayer* viewer = social_player_by_name37(srv, viewer37);

    if( !viewer )
        return;
    ToriRSServer_SendUpdateFriendlist(
        viewer,
        other37,
        ToriRSServer_FriendsVisibleTo(viewer37, other37) ? ToriRSServer_FriendsWorld(other37) : 0,
        ToriRSServer_FriendchatFriendRank(viewer37, other37));
}

/*
 * Everyone who has `name37` in their friend list hears about it.
 *
 * The reference broadcasts on login, logout, chat-mode change and all four list
 * mutations — including the ignore ones, because ignoring someone has to make
 * you disappear from *their* panel, and including friend-add, because the
 * adder's own "Friends" privacy mode may have just started letting a follower
 * see them.
 */
static void
social_broadcast_to_followers(
    struct ToriRSServer* srv,
    int64_t name37)
{
    int64_t followers[TORIRSSERVER_SOCIAL_FRIENDS_MAX];
    int count = ToriRSServer_FriendsFollowers(name37, followers, (int)(sizeof(followers) /
                                                                  sizeof(followers[0])));

    if( count > (int)(sizeof(followers) / sizeof(followers[0])) )
    {
        /* An engine ceiling, not a game outcome: say so rather than silently
         * leaving the tail of the list un-notified. */
        fprintf(stderr,
                "torirsserver: %d followers is more than the %d this broadcast can carry; "
                "the rest were not told\n",
                count,
                (int)(sizeof(followers) / sizeof(followers[0])));
        count = (int)(sizeof(followers) / sizeof(followers[0]));
    }
    for( int i = 0; i < count; i++ )
        social_send_world_update(srv, followers[i], name37);
}

/*
 * Everyone who lists a player just renamed is told the new name with the old
 * as its previous one, flagged so their client renames the row it holds
 * (ToriRSServer_SendUpdateFriendlistRenamed) instead of adding a second.
 */
static void
social_announce_rename(
    struct ToriRSServer* srv,
    int64_t name37)
{
    int64_t followers[TORIRSSERVER_SOCIAL_FRIENDS_MAX];
    int count = ToriRSServer_FriendsFollowers(name37, followers, (int)(sizeof(followers) /
                                                                  sizeof(followers[0])));

    if( count > (int)(sizeof(followers) / sizeof(followers[0])) )
        count = (int)(sizeof(followers) / sizeof(followers[0]));
    for( int i = 0; i < count; i++ )
    {
        struct ToriRSServerPlayer* viewer = social_player_by_name37(srv, followers[i]);

        if( !viewer )
            continue;
        ToriRSServer_SendUpdateFriendlistRenamed(
            viewer, name37,
            ToriRSServer_FriendsVisibleTo(followers[i], name37) ? ToriRSServer_FriendsWorld(name37)
                                                                : 0,
            ToriRSServer_FriendchatFriendRank(followers[i], name37));
    }
}

/*
 * "<name> has logged in." — the one sentence this feature adds, said by content.
 *
 * The reference has no counterpart. Its 2004 client watched the world byte in
 * UPDATE_FRIENDLIST go from 0 to non-zero and wrote its own line, so no LostCity
 * server ever worded this. The rev-230 client dropped that derivation, which
 * moves the sentence onto the server — and a sentence the server says is
 * content's (CONTENT_ARCHITECTURE.md §8.2(a)). So the engine here does exactly
 * three things and none of them is wording: it decides *who* hears (the same
 * followers the world update goes to), it applies `isVisibleTo` so a
 * notification never leaks presence a world byte would have hidden, and it hands
 * over the display name because only the engine knows it.
 *
 * `srv->active_player` is what `mes` writes to, so the follower is made active
 * around each call and the caller's own active player is put back afterwards —
 * a login runs this with the *newcomer* active and a logout runs it with the
 * departing player already gone, and neither may leak into the next statement.
 *
 * Silence when the trigger is unbound is deliberate and is the whole content
 * seam: whether a tree notifies at all is stated by whether it defines the trigger.
 */
static void
social_notify_followers(
    struct ToriRSServer* srv,
    int64_t name37,
    const char* display_name,
    int trigger)
{
    int64_t followers[TORIRSSERVER_SOCIAL_FRIENDS_MAX];
    const int max = (int)(sizeof(followers) / sizeof(followers[0]));
    struct ToriRSServerPlayer* was_active = srv->active_player;
    const char* strv[1];
    int count;

    assert(display_name);
    if( name37 == 0 || !display_name[0] )
        return;

    count = ToriRSServer_FriendsFollowers(name37, followers, max);
    if( count > max )
        count = max;

    strv[0] = display_name;
    for( int i = 0; i < count; i++ )
    {
        struct ToriRSServerPlayer* follower = social_player_by_name37(srv, followers[i]);

        if( !follower )
            continue;
        if( follower->name37 == name37 )
            continue;
        if( !ToriRSServer_FriendsVisibleTo(followers[i], name37) )
            continue;

        ToriRSServer_WorldSetActive(srv, follower);
        ToriRSServer_ScriptsRunTriggerSv(srv, trigger, -1, -1, -1, strv, 1);
    }
    ToriRSServer_WorldSetActive(srv, was_active);
}

/*
 * Cache varbit `chat_filter_private` — bits 13..15 of varp 1054
 * `chat_filter_clan`. The private chat filter's SECOND carrier, and on this
 * lane the only one that reaches the client.
 *
 * Revision 239's CHAT_FILTER_SETTINGS (opcode 124) is two bytes, public and
 * trade; the private filter has a packet of its own, opcode 5
 * CHAT_FILTER_SETTINGS_PRIVATECHAT, which this lane does not speak. It does not
 * have to, because the shipped cache already carries the private mode a second
 * way and repaints off it — `torirs_chatbox_layout`, proc 113, line 86:
 *
 *     if (chat_getfilter_private ! %varbit13674) {
 *         ~chat_set_filter_184(3, %varbit13674);
 *     }
 *     ~redraw_chat_buttons;
 *
 * and `chatbox_init` registers that proc as interface_162:0's onvartransmit
 * hook with **var1054 first in its list**. So the write IS the repaint trigger:
 * the varp transmit wakes the hook, the hook re-reads the varbit, applies it
 * through chat_setfilter (which is also what tells the CS2 side, so
 * chat_getfilter_private answers correctly for script 681) and redraws the
 * filter captions. No mid-session opcode 5 is needed.
 *
 * Nothing in this tree wrote varbit 13674 before, which is exactly why that
 * line pinned Private to "On" at every relayout.
 *
 * The value space is the one the chat button's own ops use — chat_button_onop
 * case 3 maps op 3/4/5 to 0/1/2, "Show all"/"Show friends"/"Show none" — and it
 * is the same space TORIRSSERVER_CHAT_PRIVATE_ON/FRIENDS/OFF numbers.
 *
 * `ToriRSServer_VarbitSetOn` answers -1 for a cache with no such record, which
 * every caller must tolerate: a cache without it is a cache this content does
 * not fit, not a crash.
 */
#define TORIRSSERVER_CHAT_PRIVATE_FILTER_VARBIT 13674

static void
chat_publish_private_filter_varbit(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int private_mode)
{
    assert(srv);
    assert(player);
    assert(private_mode >= TORIRSSERVER_CHAT_PRIVATE_ON);
    assert(private_mode <= TORIRSSERVER_CHAT_PRIVATE_OFF);

    ToriRSServer_VarbitSetOn(srv, player, TORIRSSERVER_CHAT_PRIVATE_FILTER_VARBIT, private_mode);
}

/*
 * The login dump — `sendFriendsListToPlayer` + `sendIgnoreListToPlayer` +
 * `FriendlistLoaded(2)`, then the follower broadcast.
 *
 * Order matters. In the authoritative rev-239 client FRIENDLIST_LOADED is a
 * zero-length marker whose handler sets social state 1 ("loading"); parsing
 * UPDATE_FRIENDLIST sets state 2. The marker must therefore come first and the
 * snapshot — including an explicit empty snapshot — must finish the sequence.
 * The older revision's status byte is still encoded by its wire adapter.
 *
 * The ignore list goes out even when it is empty. The client replaces its store
 * wholesale on this packet, so an empty one is the statement "you have no
 * ignores", which is different from never having been told.
 */
/* `me`'s whole ignore list to `player`. */
static void
social_send_ignore_list(
    struct ToriRSServerPlayer* player,
    int64_t me)
{
    int64_t ignores[TORIRSSERVER_SOCIAL_IGNORES_MAX];
    int n = ToriRSServer_FriendsIgnoreCount(me);

    if( n > (int)(sizeof(ignores) / sizeof(ignores[0])) )
        n = (int)(sizeof(ignores) / sizeof(ignores[0]));
    for( int i = 0; i < n; i++ )
        ToriRSServer_FriendsIgnoreGet(me, i, &ignores[i]);
    ToriRSServer_SendUpdateIgnorelist(player, ignores, n);
}

void
ToriRSServer_WorldSocialLogin(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    int64_t me = player->name37;
    int count;

    if( me == 0 )
        return;

    ToriRSServer_SendFriendlistLoaded(player, 2);

    count = ToriRSServer_FriendsCount(me);
    if( count == 0 )
        ToriRSServer_SendUpdateFriendlistEmpty(player);
    for( int i = 0; i < count; i++ )
    {
        int64_t friend37 = 0;
        int world = 0;

        if( ToriRSServer_FriendsGet(me, i, &friend37, &world) )
            ToriRSServer_SendUpdateFriendlist(player, friend37, world,
                                              ToriRSServer_FriendchatFriendRank(me, friend37));
    }
    social_send_ignore_list(player, me);

    /* The client's own filter UI is driven by these three, and nothing else
     * tells it what the server thinks they are. The reference has no equivalent
     * because its 2004 client kept the modes locally; at rev 230 the CS2 side
     * asks through chat_getfilter_* and the server is the source. */
    {
        int public_mode = 0, private_mode = 0, trade_mode = 0;

        ToriRSServer_FriendsChatModes(me, &public_mode, &private_mode, &trade_mode);
        ToriRSServer_SendChatFilterSettings(player, public_mode, private_mode, trade_mode);
        /* The private mode does not fit in that packet at this revision — it is
         * two bytes wide — so it goes the way the cache's own chatbox layout
         * reads it. Without this the [chat] section the save restored reached
         * the friends service and stopped there, and the filter bar came back
         * from a relogin reading "Private On" whatever the player had chosen. */
        chat_publish_private_filter_varbit(srv, player, private_mode);
    }

    social_broadcast_to_followers(srv, me);

    /*
     * After the broadcast, not before: a follower's panel should already read
     * "World 1" beside the name by the time the line about it arrives. The
     * order is only cosmetic — both are packets on the same tick — but it is
     * the order the sentence describes.
     */
    social_notify_followers(srv, me, player->display_name,
                            SS_TRIGGER_FRIENDLOGIN);

    /* Friends chat: the owner's settings, and "no channel yet" -- the empty
     * UPDATE_FRIENDCHAT_CHANNEL_FULL every recorded login burst carries
     * (RSProx index 753 [0]). A rejoin is content's (`~friendchat_login`). */
    ToriRSServer_FriendchatLogin(player);
}

/** The name37 in an 8-byte social packet, or 0 if the frame is short. */
static int64_t
social_read_name37(
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    int64_t name37;

    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    name37 = rsprot_g8_12345678(&buf);
    return rsprot_buf_ok(&buf) ? name37 : 0;
}

/*
 * The four list mutations. One handler, because the reference's four handlers
 * differ only in which repository call they make and they are otherwise
 * character-for-character identical.
 *
 * The reference checks `socialProtect || invalid_name` *before* latching, so an
 * invalid name costs the sender nothing. Here the validity check lives inside
 * the service (it owns the base-37 round-trip), so the gate is taken first and
 * an eight-byte garbage name spends the tick's one social packet. That is
 * stricter than the reference, never looser, and it is the honest option: the
 * alternative is a second public entry point on the service whose only purpose
 * is to be asked a question before the real call.
 *
 * A failure changes nothing on the player's client. LostCity is silent on
 * every path -- duplicate add, full list, delete of a name that is not there --
 * and so is this, with one exception Jagex's own server shows: an add of a
 * name that names no player is answered with a friend notification, "Unable to
 * add friend - unknown player.", and no list update (RSProx index 786 [6031],
 * [6047]; index 1702 [334]). Here that is the name base 37 cannot hold
 * (TORIRSSERVER_SOCIAL_INVALID_NAME). The rev-239 client adds a friend when the
 * update arrives (class58.method1180 only sends), so an update after a refusal
 * would list the refused name.
 */
static void
handle_social_list(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int64_t me;
    int64_t target;
    enum ToriRSServerSocialResult result;

    if( !player )
        return;
    me = player->name37;
    target = social_read_name37(payload, len);
    if( me == 0 || target == 0 )
        return;
    if( !ToriRSServer_FriendsSocialGate(player) )
        return;

    switch( name )
    {
    case PKTOUT_NAME_FRIENDLIST_ADD:
        result = ToriRSServer_FriendsAdd(me, target);
        if( result == TORIRSSERVER_SOCIAL_INVALID_NAME )
            ToriRSServer_SendMessageTyped(player, TORIRSSERVER_CHATTYPE_FRIENDNOTIFICATION,
                                          "Unable to add friend - unknown player.");
        if( result != TORIRSSERVER_SOCIAL_OK )
            break;
        /* Two updates, both the reference's: the new friend's world straight
         * back to the adder, and a broadcast because the adder's own "Friends"
         * privacy mode may now let this person see *them*. */
        social_send_world_update(srv, me, target);
        social_broadcast_to_followers(srv, me);
        break;
    case PKTOUT_NAME_FRIENDLIST_DEL:
        result = ToriRSServer_FriendsDel(me, target);
        if( result == TORIRSSERVER_SOCIAL_OK )
            ToriRSServer_FriendchatFriendRemoved(me, target);
        social_broadcast_to_followers(srv, me);
        break;
    case PKTOUT_NAME_IGNORELIST_ADD:
        result = ToriRSServer_FriendsIgnoreAdd(me, target);
        /* The rev-239 client does not add an ignore itself (class58
         * .method1218 only sends): the list changes when this answer, one
         * added entry, arrives. A wire whose client replaces the list on
         * every UPDATE_IGNORELIST (the rs wires) is sent the whole list. */
        if( result == TORIRSSERVER_SOCIAL_OK )
        {
            if( ToriRSServer_WireIgnoreListByEntry(player) )
                ToriRSServer_SendUpdateIgnorelist(player, &target, 1);
            else
                social_send_ignore_list(player, me);
        }
        social_broadcast_to_followers(srv, me);
        break;
    case PKTOUT_NAME_IGNORELIST_DEL:
        result = ToriRSServer_FriendsIgnoreDel(me, target);
        social_broadcast_to_followers(srv, me);
        break;
    default:
        return;
    }

    if( srv->verbose )
    {
        char who[32];

        base37tostr((uint64_t)target, who, (int)sizeof(who));
        fprintf(stderr, "torirsserver: <- social name=%d target=%s result=%d\n", name, who,
                (int)result);
    }
    else
        (void)result;
}

/*
 * CHAT_SETMODE: p1 public, p1 private, p1 trade.
 *
 * The reference stores all three on the player and forwards only `privateChat`
 * to the friend server, because that is the only one anything reads. Here the
 * service holds all three (single copy — FRIENDS_PRIVATE_CHAT.md §5.3 decision
 * 4) and still reads only the private one.
 *
 * Deliberately *not* gated by socialProtect: the reference's ChatSetModeHandler
 * is the one handler in this family that does not check it, and the modes are
 * not a broadcast primitive.
 */
static void
handle_chat_setmode(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct RsprotBuf buf;
    int public_mode, private_mode, trade_mode;

    (void)name;
    if( !player || player->name37 == 0 )
        return;
    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    public_mode = rsprot_g1(&buf);
    private_mode = rsprot_g1(&buf);
    trade_mode = rsprot_g1(&buf);
    if( !rsprot_buf_ok(&buf) )
        return;

    ToriRSServer_FriendsSetChatModes(player->name37, public_mode, private_mode, trade_mode);
    /* Echo, so the client's filter UI and the server's copy cannot drift — the
     * service clamps an out-of-range private mode to ON and the client has no
     * other way to learn that happened. */
    ToriRSServer_FriendsChatModes(player->name37, &public_mode, &private_mode, &trade_mode);
    ToriRSServer_SendChatFilterSettings(player, public_mode, private_mode, trade_mode);
    /* And the private mode again through its own carrier, because the echo
     * above cannot say it. The client has already applied its own choice
     * locally by the time this packet arrives, so this is not what repaints the
     * caption — it is what keeps the varbit the next relayout reads, and the
     * value the save is written from, in step with the choice. A trade-only or
     * public-only change leaves the mode alone, and
     * `ToriRSServer_WorldSetVarpOn` declines the unchanged write, so no varp
     * goes out and no relayout is provoked. */
    chat_publish_private_filter_varbit(srv, player, private_mode);
    /* A mode change is a visibility change for every follower. */
    social_broadcast_to_followers(srv, player->name37);

    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- CHAT_SETMODE public=%d private=%d trade=%d\n",
                public_mode, private_mode, trade_mode);
}

static void
world_device_send_policy(struct ToriRSServerPlayer* player);

/*
 * Revision-239 WINDOW_STATUS: p1 windowMode (1 fixed / 2 resizable), then
 * p2 width and p2 height.  Classic and Modern are deliberately indistinct on
 * this wire; their dynamic Display-row IF_BUTTON callback latches the precise
 * layout before this packet arrives.
 */
static void
handle_window_status(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int window_mode;
    int layout_mode;
    int dropdown_choice;
    int width;
    int height;
    int32_t args[1];

    (void)name;
    if( !player || len < 5 )
        return;
    window_mode = payload[0];
    width = (payload[1] << 8) | payload[2];
    height = (payload[3] << 8) | payload[4];
    if( srv->verbose )
        fprintf(stderr,
                "torirsserver: <- WINDOW_STATUS window=%d canvas=%dx%d layout=%d\n",
                window_mode, width, height, player->client_layout_mode);
    /* Consumed by this packet whatever it turns out to mean, and before the
     * revision branch that may not want it: a choice that survives its own
     * WINDOW_STATUS came from some other dropdown, and leaving it latched
     * would let it decide the NEXT layout change. */
    dropdown_choice = player->settings_dropdown_choice;
    player->settings_dropdown_choice = -1;

    ToriRSServer_PohInit(&player->poh);

    if( srv->wire && srv->wire->revision >= 239 )
    {
        if( window_mode != 1 && window_mode != 2 )
            return;
        /* A locked device stays in Fixed (the device lock, above): refused,
         * and the policy restated so the client goes back to Fixed. */
        if( window_mode == 2 && player->device_locked )
        {
            world_device_send_policy(player);
            ToriRSServer_SendMessage(player, "This device is too slow for resizable mode: it "
                                             "stays in fixed mode.");
            return;
        }
        if( window_mode == 1 )
            layout_mode = 0;
        /* The All Settings row (see handle_if_button) — newer than the belief
         * below, and the only thing that can tell Classic from Modern when the
         * change came from that panel. */
        else if( dropdown_choice == 1 || dropdown_choice == 2 )
            layout_mode = dropdown_choice;
        else if( player->client_layout_mode == 1 || player->client_layout_mode == 2 )
            layout_mode = player->client_layout_mode;
        else
            layout_mode = 1; /* leaving fixed defaults to Resizable Classic */
    }
    else if( window_mode >= 0 && window_mode <= 2 )
        layout_mode = window_mode; /* ToriRSServer's extended three-way convention */
    else
        return;

    if( player->client_layout_mode == layout_mode )
        return;
    player->client_layout_mode = layout_mode;
    /* WINDOW_STATUS is emitted before MAP_BUILD_COMPLETE during the rev-239
     * login. Remember the real canvas mode, but do not mount a gameframe into
     * the WorldView that is still being replaced. login_finish consumes the
     * latched mode once the client acknowledges the scene. */
    if( player->login_scene_pending || player->rebuild_scene_pending )
        return;
    args[0] = layout_mode;
    ToriRSServer_ScriptsRunProc(srv, "[proc,gameframe_set_mode]", args, 1);
}

/*
 * MESSAGE_PRIVATE: p8 to37, then the Huffman text (net/chat_huffman.h) over
 * the rest of the var-u8 frame.
 *
 * The text is unpacked here and packed again by the outbound encoder rather
 * than relayed as bytes, which is what the reference does
 * (MessagePrivateHandler unpacks, MessagePrivateEncoder re-packs). It costs a
 * round trip and buys the property that the server has actually read what it is
 * forwarding — the cap below is stated in packed bytes precisely because that
 * is what the reference caps, and a server that never decoded could not log,
 * filter or truncate.
 *
 * What is deliberately NOT done, because the reference does not do it either:
 * the recipient's ignore list is not consulted. Dropping ignored PMs is the
 * *client's* job (and this client does not do it yet — recorded as a parity gap
 * in FRIENDS_PRIVATE_CHAT.md §9).
 */
static int
player_chat_crown(const struct ToriRSServerPlayer* player);

static void
handle_message_private(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    struct ToriRSServerPlayer* target_player;
    int64_t me;
    int64_t target;
    char* text;
    int packed_len;

    (void)name;
    if( !player || player->name37 == 0 )
        return;
    me = player->name37;
    if( len < 8 )
        return;
    target = social_read_name37(payload, len);
    if( target == 0 )
        return;

    packed_len = len - 8;
    /* The reference's cap is on the *packed* length, not on the character count
     * (MessagePrivateHandler.ts:13 tests `input.length`, and `input` is the raw
     * slice off the wire). The number is content's; see torirs_server_friends.h. */
    if( packed_len < 0 || packed_len > ToriRSServer_FriendsCapPmBytes() )
        return;
    if( !ToriRSServer_FriendsSocialGate(player) )
        return;

    /* The packed cap above bounds the bytes, not the characters, and since
     * content set it to the frame (255, OSRS-Content 366aa26d0c; it was a
     * wordpack 100 that dropped honest Huffman lines) it never binds: 255
     * bytes of three-bit codes would be 680 characters. The chatbox sends at most
     * CHAT_HUFFMAN_TEXT_MAX, so that is what is read; a longer line, which only
     * a modified client sends, is cut there as the client's own reader cuts
     * its (deob Statics.method6719). Everything packed again from here on is
     * bounded by it. */
    text = chat_huffman_unpack_max(payload + 8, packed_len, CHAT_HUFFMAN_TEXT_MAX);

    target_player = social_player_by_name37(srv, target);
    if( target_player )
        ToriRSServer_SendMessagePrivate(
            target_player, me, ToriRSServer_FriendsNextPmId(), player_chat_crown(player), text);

    if( srv->verbose )
    {
        char who[32];

        base37tostr((uint64_t)target, who, (int)sizeof(who));
        fprintf(stderr, "torirsserver: <- MESSAGE_PRIVATE to=%s%s \"%s\"\n", who,
                target_player ? "" : " (offline; dropped)", text);
    }
    ToriMem_Free(ToriMem_Net(), text); /* chat_huffman_unpack's */
}

/*
 * MESSAGE_PUBLIC: p1 colour, p1 effect, then the Huffman text -- the body a
 * wire's translator makes of OldSchool's MessagePublic (osrs239_inbound.c).
 *
 * Read and packed again, as MESSAGE_PRIVATE above is. The packed bytes were
 * relayed verbatim until 2026-12-02, and the bytes bound nothing: 200 'e' are
 * 77 packed bytes, so a modified client's 200-character line went over every
 * head in view, while an 80-character line of 22-bit codes (221 bytes) that
 * the chatbox CAN type did not fit the 80-byte block and was refused without
 * a word. Reading it bounds the characters at CHAT_HUFFMAN_TEXT_MAX, and the
 * block is sized from that (CHAT_HUFFMAN_PACK_CAP).
 *
 * The sender is in its own view, so this is also the line's echo: the client
 * adds the chatbox row and the overhead bubble from the PLAYER_INFO block it
 * gets back, not from what it typed. Nothing here is sent to the sender
 * specially.
 */
/*
 * The crown a public line carries: an index into the client's crown table
 * (src/game/rs_chat.c `k_chat_crowns`), which is the reference's class292.
 * 0 is no crown; 1 and 2 are the staff crowns -- the player moderator's
 * silver and the Jagex moderator's gold -- by the login's staff level, which
 * an account's `admin = 1` sets to 2. Staff outrank the account-mode helm,
 * as on OldSchool. The rest is that helm, by the value of
 * `varbit_ironman`. A private message carries the same crown.
 */
static int
player_chat_crown(const struct ToriRSServerPlayer* player)
{
    /* Indexed by `varbit_ironman`: none, Ironman, Ultimate, Hardcore,
     * Group, Hardcore Group, Unranked Group. */
    static int const k_mode_crowns[] = { 0, 3, 4, 5, 7, 8, 9 };
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();
    int mode;

    assert(player);
    if( player->staff_level >= 2 )
        return 2;
    if( player->staff_level == 1 )
        return 1;
    if( ids->varbit_ironman < 0 )
        return 0;
    mode = ToriRSServer_VarbitGet(player, ids->varbit_ironman);
    assert(mode >= 0);
    if( mode >= (int)(sizeof(k_mode_crowns) / sizeof(k_mode_crowns[0])) )
        return 0;
    return k_mode_crowns[mode];
}

static void
handle_message_public(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int type;
    int packed_len;

    (void)name;
    if( !player )
        return;
    /* Three header bytes (type, colour, effect: wire_in.c's normalised
     * MessagePublic) and at least one packed byte. Under that there is no
     * message, which is a malformed frame rather than an empty one: the
     * client's own submit path never sends a blank line. */
    if( len < 4 )
        return;
    type = payload[0];
    packed_len = len - 3;

    /*
     * Type 2 is a friends-chat line: the client sends it as MESSAGE_PUBLIC
     * with the slash it was typed with (RSProx index 236 [131155]
     * `type=2, message="/sup fellas"`), and it goes to the channel, never
     * over the speaker's head.
     *
     * Type 3 is a clan line ("//", "///"); this server has no clans, so it is
     * said nowhere -- it was said aloud before, which is the leak a clan
     * line must never be.
     */
    if( type == 2 )
    {
        char* text = chat_huffman_unpack_max(payload + 3, packed_len, CHAT_HUFFMAN_TEXT_MAX);

        if( srv->verbose )
            fprintf(stderr, "torirsserver: <- MESSAGE_PUBLIC friendschat \"%s\"\n", text);
        ToriRSServer_FriendchatSay(player, text, player_chat_crown(player));
        ToriMem_Free(ToriMem_Net(), text); /* chat_huffman_unpack's */
        return;
    }
    if( type == 3 )
        return;

    {
        char* text = chat_huffman_unpack_max(payload + 3, packed_len, CHAT_HUFFMAN_TEXT_MAX);

        player->chat_colour_effect = (payload[1] << 8) | payload[2];
        player->chat_type = player_chat_crown(player);
        player->chat_len =
            chat_huffman_pack(player->chat_data, (int)sizeof(player->chat_data), text);
        player->masks |= TORIRSSERVER_PMASK_CHAT;
        if( srv->verbose )
            fprintf(
                stderr,
                "torirsserver: <- MESSAGE_PUBLIC colour=%d effect=%d \"%s\"\n",
                payload[1],
                payload[2],
                text);
        ToriMem_Free(ToriMem_Net(), text); /* chat_huffman_unpack's */
    }
}

/*
 * The friends-chat packets: a NUL-terminated name (none for the leave), and
 * for SETRANK the rank before it (wire_in.c's normalised body; the revisions
 * order and transform the two differently, RSProt's FriendChatSetRank v1..v10).
 * The service in torirs_server_friendchat.c decides everything.
 */
static int
friendchat_read_name(
    const uint8_t* payload,
    int len,
    char* out,
    int size)
{
    int text_len = 0;

    out[0] = '\0';
    while( text_len < len && payload[text_len] != 0 )
        text_len++;
    if( text_len >= len || text_len >= size )
        return 0;
    memcpy(out, payload, (size_t)text_len);
    out[text_len] = '\0';
    return 1;
}

static void
handle_friendchat(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    char who[32];

    if( !player )
        return;
    switch( name )
    {
    case PKTOUT_NAME_FRIENDCHAT_JOIN_LEAVE:
        /* An empty body is the leave (RSProt's `has_name` loop not taken). */
        if( len == 0 )
        {
            ToriRSServer_FriendchatJoinLeave(player, NULL);
            return;
        }
        if( friendchat_read_name(payload, len, who, (int)sizeof(who)) )
            ToriRSServer_FriendchatJoinLeave(player, who);
        return;
    case PKTOUT_NAME_FRIENDCHAT_KICK:
        if( friendchat_read_name(payload, len, who, (int)sizeof(who)) )
            ToriRSServer_FriendchatKick(player, who);
        return;
    case PKTOUT_NAME_FRIENDCHAT_SETRANK:
        if( len >= 2 && friendchat_read_name(payload + 1, len - 1, who, (int)sizeof(who)) )
            ToriRSServer_FriendchatSetRank(player, who, payload[0]);
        return;
    default:
        return;
    }
}

typedef void (*ToriRSServerPacketHandler)(
    struct ToriRSServer* srv,
    int name,
    const uint8_t* payload,
    int len);

struct ToriRSServerPacketRoute
{
    int name;
    ToriRSServerPacketHandler handler;
};

/*
 * Packets which ask the player actor to do something in the game world.
 *
 * Keep transport/liveness, scene acknowledgements, camera telemetry and
 * social/chat packets outside this set: an action lock is a boss mechanic, not
 * a frozen connection. The contiguous ranges are canonical packet-name
 * families (not revision opcodes), so the same gate covers rev 230 and 239.
 */
int
player_action_packet(int name)
{
    if( (name >= PKTOUT_NAME_OPOBJ1 && name <= PKTOUT_NAME_OPOBJU) ||
        (name >= PKTOUT_NAME_OPNPC1 && name <= PKTOUT_NAME_OPNPCU) ||
        (name >= PKTOUT_NAME_OPLOC1 && name <= PKTOUT_NAME_OPLOCU) ||
        (name >= PKTOUT_NAME_OPPLAYER1 && name <= PKTOUT_NAME_OPPLAYERU) ||
        (name >= PKTOUT_NAME_OPHELD1 && name <= PKTOUT_NAME_OPHELDU) ||
        (name >= PKTOUT_NAME_INV_BUTTON1 && name <= PKTOUT_NAME_INV_BUTTOND) ||
        (name >= PKTOUT_NAME_IF_BUTTON1 && name <= PKTOUT_NAME_IF_BUTTON10) ||
        (name >= PKTOUT_NAME_RESUME_PAUSEBUTTON &&
         name <= PKTOUT_NAME_RESUME_P_OBJDIALOG) )
        return 1;

    switch( name )
    {
    case PKTOUT_NAME_IF_BUTTON:
    case PKTOUT_NAME_IF_BUTTONX:
    case PKTOUT_NAME_IF_SUBOP:
    case PKTOUT_NAME_IF_SCRIPT_TRIGGER:
    case PKTOUT_NAME_IF_BUTTONT:
    case PKTOUT_NAME_CLICK_WORLD_MAP:
    case PKTOUT_NAME_MOVE_OPCLICK:
    case PKTOUT_NAME_MOVE_MINIMAPCLICK:
    case PKTOUT_NAME_MOVE_GAMECLICK:
    case PKTOUT_NAME_SET_HEADING:
    case PKTOUT_NAME_CLIENT_CHEAT:
        return 1;
    default:
        return 0;
    }
}

/*
 * The subset of the above a STUN refuses.
 *
 * Narrower than `player_action_packet` on purpose, and the difference is the
 * point of having two predicates. A stunned player in OldSchool can still eat,
 * drink, switch gear and flick a protection prayer — those are inventory,
 * equipment and interface clicks, and surviving a stun is exactly what they
 * are for. What a stun takes away is the ability to go anywhere or touch
 * anything in the world: movement and the four world-interaction families.
 *
 * OPHELD is on the allowed side deliberately: it is "use the thing in my
 * inventory" (eat, wield, drink), while using an item ON something in the
 * world arrives as OPOBJU / OPNPCU / OPLOCU / OPPLAYERU, which are refused
 * with the rest of their families.
 */
int
player_stun_blocks_packet(int name)
{
    if( (name >= PKTOUT_NAME_OPOBJ1 && name <= PKTOUT_NAME_OPOBJU) ||
        (name >= PKTOUT_NAME_OPNPC1 && name <= PKTOUT_NAME_OPNPCU) ||
        (name >= PKTOUT_NAME_OPLOC1 && name <= PKTOUT_NAME_OPLOCU) ||
        (name >= PKTOUT_NAME_OPPLAYER1 && name <= PKTOUT_NAME_OPPLAYERU) )
        return 1;

    switch( name )
    {
    case PKTOUT_NAME_MOVE_OPCLICK:
    case PKTOUT_NAME_MOVE_MINIMAPCLICK:
    case PKTOUT_NAME_MOVE_GAMECLICK:
    case PKTOUT_NAME_SET_HEADING:
    case PKTOUT_NAME_CLICK_WORLD_MAP:
        return 1;
    default:
        return 0;
    }
}

/*
 * The packets a DELAYED player's client may not act with (see
 * `player_delayed`): the held-item and inventory-button families, whose
 * handlers start a script on the spot.
 *
 * LostCity refuses these outright while delayed (OpHeldHandler.ts:16,
 * OpHeldTHandler.ts:16, OpHeldUHandler.ts:16, InvButtonHandler.ts:14,
 * InvButtonDHandler.ts:40), and so does this.
 *
 * The WORLD ops (OPNPC/OPLOC/OPOBJ/OPPLAYER and their T/U forms) and the
 * move clicks are a stated divergence. The reference refuses them too (the
 * same `if (player.delayed)` opening in each handler, and World.ts:618-623);
 * here they are accepted and the op only LATCHES the interaction, which
 * `player_delayed` then keeps from firing until the delay is over
 * (`ToriRSServer_WorldProcessInteraction`, `phase_player`). What the
 * reference's refusal protects -- no trigger starting on top of a parked
 * script -- holds either way; refusing as well broke committed quest tests
 * that press a loc while the door they just walked through is still in its
 * p_delay (desertrescue useAnvil, seam24 build/quest_gate/desertrescue), and
 * content here walks during a p_delay on purpose (home_teleport.rs2's
 * cancel-by-walk: "p_delay does not stop movement in this engine").
 *
 * Before any of this an OPNPC1 clicked beside Al Shabim while
 * [proc,mercenary_attack] sat in its p_delay ran [opnpc1,al_shabim] at once
 * from the handler; its first ~chatnpc then lost the one-parked-script race
 * ("dropping [proc,chatnpc_anim], which suspended while
 * [proc,mercenary_attack] waits") and left 'Hello Effendi!' mounted with
 * nothing to resume it (seam23, desertrescue).
 *
 * The interface family is not here: rev 239 carries world, inventory and
 * plain widget ops in the same IF_BUTTONX, so those are asked at the point
 * each would start a script (`if_button_refused_while_delayed`).
 */
static int
player_delayed_blocks_packet(int name)
{
    return (name >= PKTOUT_NAME_OPHELD1 && name <= PKTOUT_NAME_OPHELDU) ||
           (name >= PKTOUT_NAME_INV_BUTTON1 && name <= PKTOUT_NAME_INV_BUTTOND);
}

/*
 * The routing table. Adding a packet is a line here plus a handler; nothing
 * else in the file has to change, which is the whole point of it being a table.
 */
static const struct ToriRSServerPacketRoute k_packet_routes[] = {
    { PKTOUT_NAME_SET_HEADING, handle_set_heading },
    { PKTOUT_NAME_MOVE_GAMECLICK, handle_move_gameclick },
    { PKTOUT_NAME_MOVE_MINIMAPCLICK, handle_move_minimapclick },

    { PKTOUT_NAME_OPHELD1, handle_opheld_packet },
    { PKTOUT_NAME_OPHELD2, handle_opheld_packet },
    { PKTOUT_NAME_OPHELD3, handle_opheld_packet },
    { PKTOUT_NAME_OPHELD4, handle_opheld_packet },
    { PKTOUT_NAME_OPHELD5, handle_opheld_packet },

    { PKTOUT_NAME_INV_BUTTON1, handle_opheld_packet },
    { PKTOUT_NAME_INV_BUTTON2, handle_opheld_packet },
    { PKTOUT_NAME_INV_BUTTON3, handle_opheld_packet },
    { PKTOUT_NAME_INV_BUTTON4, handle_opheld_packet },
    { PKTOUT_NAME_INV_BUTTON5, handle_opheld_packet },
    { PKTOUT_NAME_INV_BUTTOND, handle_inv_buttond_packet },

    { PKTOUT_NAME_OPNPC1, handle_opnpc_packet },
    { PKTOUT_NAME_OPNPC2, handle_opnpc_packet },
    { PKTOUT_NAME_OPNPC3, handle_opnpc_packet },
    { PKTOUT_NAME_OPNPC4, handle_opnpc_packet },
    { PKTOUT_NAME_OPNPC5, handle_opnpc_packet },

    { PKTOUT_NAME_OPLOC1, handle_oploc_packet },
    { PKTOUT_NAME_OPLOC2, handle_oploc_packet },
    { PKTOUT_NAME_OPLOC3, handle_oploc_packet },
    { PKTOUT_NAME_OPLOC4, handle_oploc_packet },
    { PKTOUT_NAME_OPLOC5, handle_oploc_packet },

    { PKTOUT_NAME_OPOBJ1, handle_opobj_packet },
    { PKTOUT_NAME_OPOBJ2, handle_opobj_packet },
    { PKTOUT_NAME_OPOBJ3, handle_opobj_packet },
    { PKTOUT_NAME_OPOBJ4, handle_opobj_packet },
    { PKTOUT_NAME_OPOBJ5, handle_opobj_packet },

    /* "Use A on B". The client has emitted all four since the minimenu learned
     * about objsel; nothing here had a row for them, so they were dropped as
     * unrouted and every `*u` script in the tree was unreachable. */
    { PKTOUT_NAME_OPHELDU, handle_opheldu_packet },
    { PKTOUT_NAME_OPLOCU, handle_oplocu_packet },
    { PKTOUT_NAME_OPNPCU, handle_opnpcu_packet },
    { PKTOUT_NAME_OPOBJU, handle_opobju_packet },
    { PKTOUT_NAME_OPHELDT, handle_opheldt_packet },
    { PKTOUT_NAME_OPLOCT, handle_oploct_packet },
    { PKTOUT_NAME_OPNPCT, handle_opnpct_packet },
    { PKTOUT_NAME_OPOBJT, handle_opobjt_packet },
    { PKTOUT_NAME_OPPLAYERT, handle_opplayert_packet },
    { PKTOUT_NAME_OPPLAYERU, handle_opplayeru_packet },

    { PKTOUT_NAME_IF_BUTTON, handle_if_button },
    { PKTOUT_NAME_IF_BUTTON1, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTON2, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTON3, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTON4, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTON5, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTON6, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTON7, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTON8, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTON9, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTON10, handle_if_button_op },
    { PKTOUT_NAME_IF_BUTTONX, handle_if_buttonx_packet },
    { PKTOUT_NAME_IF_SUBOP, handle_if_buttonx_packet },
    { PKTOUT_NAME_IF_SCRIPT_TRIGGER, handle_if_script_trigger },

    { PKTOUT_NAME_RESUME_PAUSEBUTTON, handle_resume_pausebutton },
    { PKTOUT_NAME_RESUME_P_COUNTDIALOG, handle_resume_countdialog },
    { PKTOUT_NAME_RESUME_P_NAMEDIALOG, handle_resume_textdialog },
    { PKTOUT_NAME_RESUME_P_STRINGDIALOG, handle_resume_textdialog },
    { PKTOUT_NAME_RESUME_P_COUNTDIALOG_LONG, handle_resume_countdialog_long },
    { PKTOUT_NAME_RESUME_P_OBJDIALOG, handle_resume_objdialog },
    { PKTOUT_NAME_CLICK_WORLD_MAP, handle_click_world_map },
    { PKTOUT_NAME_CLOSE_MODAL, handle_close_modal },
    { PKTOUT_NAME_IDK_SAVEDESIGN, handle_idk_savedesign },
    { PKTOUT_NAME_IDLE_TIMER, handle_idle_logout },
    { PKTOUT_NAME_NO_TIMEOUT, handle_idle_timer },
    { PKTOUT_NAME_EVENT_MOUSE_MOVE, handle_idle_timer },
    { PKTOUT_NAME_MAP_BUILD_COMPLETE, handle_map_build_complete },
    { PKTOUT_NAME_EVENT_APPLET_FOCUS, handle_idle_timer },
    { PKTOUT_NAME_CLIENT_CHEAT, handle_cheat_packet },
    { PKTOUT_NAME_OPNPC6, handle_examine_packet },
    { PKTOUT_NAME_OPWORLDENTITY1, handle_opworldentity_packet },
    { PKTOUT_NAME_OPWORLDENTITY2, handle_opworldentity_packet },
    { PKTOUT_NAME_OPWORLDENTITY3, handle_opworldentity_packet },
    { PKTOUT_NAME_OPWORLDENTITY4, handle_opworldentity_packet },
    { PKTOUT_NAME_OPWORLDENTITY5, handle_opworldentity_packet },
    { PKTOUT_NAME_OPWORLDENTITY6, handle_opworldentity_packet },
    { PKTOUT_NAME_OPLOC6, handle_examine_packet },

    { PKTOUT_NAME_FRIENDLIST_ADD, handle_social_list },
    { PKTOUT_NAME_FRIENDLIST_DEL, handle_social_list },
    { PKTOUT_NAME_IGNORELIST_ADD, handle_social_list },
    { PKTOUT_NAME_IGNORELIST_DEL, handle_social_list },
    { PKTOUT_NAME_CHAT_SETMODE, handle_chat_setmode },
    { PKTOUT_NAME_MESSAGE_PRIVATE, handle_message_private },
    { PKTOUT_NAME_MESSAGE_PUBLIC, handle_message_public },
    { PKTOUT_NAME_FRIENDCHAT_JOIN_LEAVE, handle_friendchat },
    { PKTOUT_NAME_FRIENDCHAT_KICK, handle_friendchat },
    { PKTOUT_NAME_FRIENDCHAT_SETRANK, handle_friendchat },
    { PKTOUT_NAME_WINDOW_STATUS, handle_window_status },
};

/* A client input in the tick log (trigger -4): interface presses and
 * resumes, which no trigger row names, and every input this dispatcher
 * DROPS, with the reason -- a live seat's press thrown away behind the scene
 * barrier and repeated a tick later looked, from the logs, like the press
 * itself landing late (relay rc, 2026-10-10). The body's first bytes ride in
 * the label as hex. */
static void
world_ticklog_packet(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int name,
    const uint8_t* payload,
    int len,
    char const* verdict)
{
    char label[TORIRSSERVER_TICKLOG_LABEL_MAX];
    int at;

    at = snprintf(label, sizeof(label), "[pkt %d %s", name, verdict);
    for( int i = 0; i < len && i < 12 && at < (int)sizeof(label) - 4; i++ )
        at += snprintf(label + at, sizeof(label) - (size_t)at, "%s%02x", i == 0 ? " " : "", payload[i]);
    snprintf(label + at, sizeof(label) - (size_t)at, "]");
    ToriRSServer_TicklogInput(srv, player, -4, name, -1, label);
}

static int
world_packet_is_game_input(int name)
{
    return name != PKTOUT_NAME_MAP_BUILD_COMPLETE && name != PKTOUT_NAME_WINDOW_STATUS &&
           name != PKTOUT_NAME_IDLE_TIMER && name != PKTOUT_NAME_NO_TIMEOUT &&
           name != PKTOUT_NAME_EVENT_MOUSE_MOVE && name != PKTOUT_NAME_EVENT_APPLET_FOCUS;
}

static int
world_packet_is_interface_input(int name)
{
    return name == PKTOUT_NAME_IF_BUTTON || name == PKTOUT_NAME_IF_BUTTONX ||
           name == PKTOUT_NAME_IF_SUBOP || name == PKTOUT_NAME_IF_SCRIPT_TRIGGER ||
           (name >= PKTOUT_NAME_IF_BUTTON1 && name <= PKTOUT_NAME_IF_BUTTON9) ||
           name == PKTOUT_NAME_IF_BUTTON10 ||
           (name >= PKTOUT_NAME_RESUME_PAUSEBUTTON && name <= PKTOUT_NAME_RESUME_P_OBJDIALOG) ||
           name == PKTOUT_NAME_CLOSE_MODAL;
}

void
ToriRSServer_WorldHandle(
    struct ToriRSServerPlayer* player,
    int name,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServer* srv;

    /* A packet from a session with no player is a packet from a connection that
     * was refused a slot, or one still mid-handshake. Dropping it is the only
     * safe answer: every handler below writes player state. */
    assert(player);
    if( !player->active )
        return;
    srv = player->world;
    ToriRSServer_WorldSetActive(srv, player);
    /* The reference's `lastResponse` (NetworkPlayer.decodeIn): any packet,
     * keepalives included, says the client is there.
     *
     * Only for a player with a client. A slot with no session (the in-process
     * fixture player the selftest stands up) logs in with this clock at
     * TORIRSSERVER_INPUT_TICK_NEVER -- "no client to time out" -- and a packet
     * handed straight to the world must not arm it: the fixture sends input
     * when its test clicks and nothing in between, so its first click started
     * phase_logouts' 100-tick no-response clock and every stanza longer than
     * that found its player logging out. `ToriRSServer_PlayerIsValid` then
     * answered false, and npcs dropped the player as a target (the cow, the
     * goblin, ToA and ToB bosses never swung), hunts skipped them, and their
     * interactions ended. */
    if( player->session )
        player->last_response_tick = (int32_t)srv->tick;

    /* A loading rev-239 WorldView is not a playable client. It may report its
     * canvas and liveness, but clicks/resumes/movement must not start scripts
     * whose interface and entity state have not been installed yet. */
    if( (player->login_scene_pending || player->rebuild_scene_pending) &&
        world_packet_is_game_input(name) )
    {
        world_ticklog_packet(srv, player, name, payload, len, "dropped:scene");
        if( srv->verbose )
            fprintf(stderr, "torirsserver: <- packet name %d dropped behind scene barrier\n",
                    name);
        return;
    }

    if( player->action_locked && player_action_packet(name) )
    {
        map_flag_restate_refused_move(player, name);
        world_ticklog_packet(srv, player, name, payload, len, "dropped:locked");
        if( srv->verbose )
            fprintf(stderr, "torirsserver: <- player action packet name %d dropped while locked\n",
                    name);
        return;
    }

    if( player->stun_ticks > 0 && player_stun_blocks_packet(name) )
    {
        map_flag_restate_refused_move(player, name);
        world_ticklog_packet(srv, player, name, payload, len, "dropped:stunned");
        if( srv->verbose )
            fprintf(stderr, "torirsserver: <- player packet name %d dropped while stunned (%d)\n",
                    name, player->stun_ticks);
        return;
    }

    if( player_delayed_blocks_packet(name) && player_delayed(srv, player) )
    {
        world_ticklog_packet(srv, player, name, payload, len, "dropped:delayed");
        if( srv->verbose )
            fprintf(stderr,
                    "torirsserver: <- player packet name %d refused: player is delayed "
                    "(p_delay until tick %d)\n",
                    name, player->delayed_until);
        return;
    }

    /*
     * Somebody is at the keyboard.
     *
     * Everything the client sends is either an input (a click, a walk, a key, a
     * button, a chat line) or one of the four packets it sends BECAUSE nobody
     * is: two keepalives, the scene ack, and the canvas report. Only the first
     * class may reset the AFK clock — counting the keepalives would make the
     * clock unreachable and TORIRSSERVER_AFK_COMBAT_TICKS dead code.
     *
     * Set before the handler runs, not after: an OPNPC's own handler engages
     * combat, and it must see a clock this packet has already reset.
     */
    if( name != PKTOUT_NAME_NO_TIMEOUT && name != PKTOUT_NAME_IDLE_TIMER &&
        name != PKTOUT_NAME_MAP_BUILD_COMPLETE && name != PKTOUT_NAME_WINDOW_STATUS )
        player->last_input_tick = (int32_t)srv->tick;
    if( world_packet_is_interface_input(name) )
        world_ticklog_packet(srv, player, name, payload, len, "ok");

    for( size_t i = 0; i < sizeof(k_packet_routes) / sizeof(k_packet_routes[0]); i++ )
    {
        if( k_packet_routes[i].name != name )
            continue;
        k_packet_routes[i].handler(srv, name, payload, len);
        return;
    }

    /* A packet with no route is not an error: the client sends plenty this
     * server has no use for (camera, focus, idle). The session layer already
     * framed it correctly, so ignoring it costs nothing. */
    if( srv->verbose )
        fprintf(stderr, "torirsserver: <- unrouted packet name %d (%d bytes)\n", name, len);
}


/* ------------------------------------------------------------------ */
/* Death                                                               */
/* ------------------------------------------------------------------ */

/*
 * An npc reached zero hitpoints. Dispatch only — this function has no body.
 *
 * `[ai_queue3,<npc>]` is LostCity's death trigger and its scripts are the drop
 * table: a sequence of `obj_add(npc_coord, ...)` calls under a `random(128)`
 * roll, exactly as the reference writes them. What an npc nothing binds leaves
 * behind is `[ai_queue3,_]` in skill_combat/npc_combat.rs2, which is where the
 * reference states it too (`[ai_queue3,_] gosub(npc_default_death)`).
 *
 * That last sentence used to be `TORIRSSERVER_FALLBACK_AI_QUEUE3`: five lines here
 * that read `ToriRSServerNpcDef.death_drop` and called `ToriRSServer_WorldObjAdd`
 * whenever nothing was bound. The row is deleted and the fallback count is 6.
 * The field stays — `record_authored_param` files the same value under param id
 * 2634 for `npc_param` to read, and the server band carries it on the wire
 * (`fields/npc.ini`, opcode 151) — but no engine logic reads it any more.
 *
 * Everything else about a death is still engine and stays here: hitpoints, the
 * death animation, the delay and the despawn (PORTING_GUIDE §2.3). That is why
 * all 76 ported drop tables dropped the reference's `gosub(npc_death)` —
 * `drop_tables/scripts/shared_droptables.rs2` note 1.
 *
 * The reference binds 16 of `drop tables/`'s 94 `[ai_queue3]` triggers to an npc
 * *category* rather than to an npc, so this dispatch has to offer the category
 * rung or those 16 tables can never bind. It used to pass a literal -1 on the
 * strength of a claim that this cache carries no npc category; it carries one on
 * 9,149 of its 16,292 records (triage §16.1), and `ToriRSServer_NpcCategory()` reads
 * it. Adopting it here is additive: the lookup chain is exact type -> category ->
 * global, so an npc whose type is bound is unaffected, and a category nothing
 * binds now falls to the `_` rung instead of to C.
 *
 * Measured rather than assumed, on `[ai_queue3,_chicken]` (category 444) against
 * `chicken_brown`, an npc of that category with no binding of its own:
 * with -1 the script does not run, with the category it does. The category rung
 * is load-bearing in a second way now that `_` is bound: without it a chicken
 * would fall past its own table to the default drop and leave bones and no
 * chicken. The selftest section "the death drop is content's" pins that.
 */
void
ToriRSServer_WorldNpcDied(
    struct ToriRSServer* srv,
    int slot)
{
    struct ToriRSServerNpc* npc = &srv->npcs[slot];
    /* The type it died AS: a death transformation (`npc_setdeathtype`) has
     * already changed what the client sees, not which death this is. */
    int const type = npc->died_as > 0 ? npc->died_as - 1 : npc->type;

    ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_AI_QUEUE3, type,
                                ToriRSServer_NpcCategory(type), slot);
    /*
     * Slayer kill credit — always, after the drop table, unless the death
     * animation's tick already paid it (`npc_death_step` ARRIVE).
     *
     * `[ai_queue3]` is exclusive (type → category → `_`), so a drop-table bind
     * suppresses `[ai_queue3,_]` and any credit hung only there would miss the
     * npcs players actually kill. Same shape as `npc_default_chat` through
     * `ToriRSServer_ScriptsRunProcOnNpc`: content owns the policy
     * (`[proc,slayer_on_npc_kill]`); the engine only promises the call. Missing
     * the proc is a silent no-op (scripts not loaded / older packs).
     */
    if( npc->slayer_credited )
        npc->slayer_credited = 0;
    else
        ToriRSServer_WorldNpcSlayerCredit(srv, slot);
    /* Boss kill counts, for the same reason and in the same shape: a boss's
     * `[ai_queue3]` is its own encounter script, so a count hung on any one
     * of them misses the rest. Content decides which npc is whose boss
     * (`[proc,collection_kc_on_kill]`, interface_collection/). */
    ToriRSServer_ScriptsRunProcOnNpc(srv, "[proc,collection_kc_on_kill]", slot);
}

void
ToriRSServer_WorldNpcSlayerCredit(
    struct ToriRSServer* srv,
    int slot)
{
    ToriRSServer_ScriptsRunProcOnNpc(srv, "[proc,slayer_on_npc_kill]", slot);
}

/*
 * There is no player respawn function here any more.
 *
 * It used to teleport the player to `g_home_x`/`g_home_z`, heal them, clear the
 * prayers and say "You wake up in Lumbridge." — a respawn point, a restore
 * policy and a string, none of which are the engine's. All four are
 * `[queue,player_death]` in player/death.rs2 now, built out of `p_teleport`,
 * `stat_heal`, `healenergy` and `mes`, which are the same ops any content
 * author has.
 */

/* ------------------------------------------------------------------ */
/* Login + tick                                                        */
/* ------------------------------------------------------------------ */

int
ToriRSServer_PlayerIsMobile(const struct ToriRSServerPlayer* player)
{
    assert(player);
    switch( player->client_type )
    {
    case 2: /* ANDROID */
    case 3: /* IOS */
    case 7: /* ENHANCED_ANDROID */
    case 8: /* ENHANCED_IOS */
        return 1;
    default:
        break;
    }
    return player->platform_type == 2 /* ANDROID */ || player->platform_type == 3 /* APPLE */;
}

/*
 * A varp id by symbol.
 *
 * Every varp the engine itself writes goes through here rather than through a
 * `#define`: the tree's varp names are the one place an id lives, and the
 * engine and the scripts then name the same thing. Resolved per call rather
 * than cached because the content tree loads after the world does — a value
 * cached at init would be the -1 from before the load.
 */
int
ToriRSServer_WorldVarp(const char* symbol)
{
    return ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP, symbol);
}


/*
 * The combat_level varbit interface 593 builds itself from.
 *
 * `combat_level` is the number printed above the buttons, by the same formula
 * the minimenu colours npc levels with.
 *
 * `combat_weapon_category` is no longer computed here — content writes
 * %combat_weapon_category via ~combat_weapon_category_sync on equip/unequip.
 *
 * Level is written whenever its input changes — equipping, unequipping or
 * gaining a level — because a varbit the client is never told about reads as 0.
 */
void
ToriRSServer_WorldSyncCombatVarbits(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int level_varbit = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT, "varbit_combatlevel_transmit");
    int level = ToriRSServer_CombatLevel(player);

    /*
     * Compared before writing, unlike an ordinary varp write.
     *
     * A varp assignment always transmits — that is the reference's rule and
     * [login]'s `%varp_com_mode = %varp_com_mode;` resync depends on it.
     * But this is *derived*: it is recomputed every tick from the stats, so
     * writing unconditionally would put a varp on the wire fifty times a minute
     * for a value that has not moved.
     * Derived state compares; authored state does not.
     */
    if( level_varbit >= 0 && ToriRSServer_VarbitGet(player, level_varbit) != level )
        ToriRSServer_VarbitSet(srv, level_varbit, level);
}

/*
 * The attack style lives in the `com_mode` varp and nowhere else.
 *
 * Resolved by symbol rather than by number so the engine and the content name
 * the same thing: the tree's varp names say com_mode is 43, and if that ever
 * changes there is one place to change it. Resolved on each call rather than
 * cached because the content tree loads after the world does, and a cached -1
 * would outlive the load.
 */
static int
attack_style_varp(void)
{
    return ToriRSServer_WorldVarp("varp_com_mode");
}

int
ToriRSServer_WorldAttackStyle(const struct ToriRSServer* srv)
{
    int varp = attack_style_varp();

    if( ToriRSServer_VarpSlot(varp) < 0 )
        return TORIRSSERVER_STYLE_ACCURATE;
    return ToriRSServer_Varp(srv->active_player, varp);
}

/*
 * A varp has been written: put it on the wire NOW.
 *
 * "Now" rather than "in phase 10", and the difference is a correctness one that
 * only shows up in interface content. The reference encodes the packet inside
 * the setter —
 *
 *     // Player.ts:1763
 *     setVar(id, value) { ... this.vars[varp.id] = value;
 *                             if (varp.transmit) this.writeVarp(id, value); }
 *
 * — and `if_opensub` writes immediately too, so **a script's source order is the
 * packet order**. Content relies on that. Slayer Rewards is the case that found
 * it:
 *
 *     %slayer_master_in_focus = $master;
 *     if_opensub(toplevel_osrs_stretch:mainmodal, slayer_rewards, 0);
 *
 * Interface 426's onload chain reads that varbit four times as it lays itself
 * out — the price of cancelling a task, the price of blocking one, what is in
 * each block slot, which master's task table "View List" shows. Batching the
 * varp to the end of the tick put the mount first, so the panel drew the
 * *default* master's prices (100 points instead of Turael's 40) and its task
 * list came up empty, with every packet present and correct on the wire and
 * nothing to see in the log but the order.
 *
 * Nothing generic can fix that downstream: the Tasks tab's own
 * `if_setonvartransmit` does not list this varp, so a late write does not even
 * repaint it. The panel is built once, from whatever the client knew at mount.
 *
 * What batching bought was a dedupe — a varbit is a bit range inside a varp, so
 * the bank's ten settings all land in varp 115 and used to queue it ten times.
 * Sending ten packets is what the reference does (ten `setVarBit` calls are ten
 * `writeVarp`s), it is what the client already tolerates, and it costs six bytes
 * each. The fixed 64-entry change list is gone with it, and so is the silent
 * drop past its end.
 *
 * An untransmitted varp still costs nothing: `transmit=` in the .varp config
 * decides, an undeclared varp is server-only, and the check is here rather than
 * at the call site so every writer gets it.
 */
void
ToriRSServer_WorldMarkVarp(
    struct ToriRSServerPlayer* player,
    int varp)
{
    const struct ToriRSServerVarpDef* def;
    int32_t value;

    if( ToriRSServer_VarpSlot(varp) < 0 )
        return;
    def = ToriRSServer_ContentVarp(varp);
    if( !def || !def->transmit )
        return;
    /*
     * A reconnecting session has not been told the login verdict yet.
     *
     * `session->reconnect` is set by the GAMERECONNECT handshake and cleared in
     * ToriRSServer_WorldLogin the instant ToriRSServer_SendReconnectOk returns,
     * so while it is true this client is still reading the LOGIN stream and has
     * not started framing game packets. RECONNECT_OK is deferred that far on
     * purpose: it carries the player-info init block, and the block states
     * where the player is, which is not known until the save has been read.
     *
     * What was not accounted for is that the read itself SENDS. A save that
     * puts the player on a boat runs the deck reconstruction
     * (ToriRSServer_VesselLogin -> vessel_deck_built -> ToriRSServer_VarbitSet),
     * and each of those varbits lands here, four or more packets ahead of the
     * response. The client is in OSRS239_AWAIT_REPLY, so it reads the first
     * ISAAC-scrambled byte of the first one as the login verdict and dies with
     * "osrs239 login: rejected reply=<n>" -- n being whatever the keystream
     * produced, which is why the same failure was reported as 195, 239 and 16
     * on three different runs and looked intermittent. Measured: an ASHORE save
     * writes no varps in this window and reconnects cleanly every time.
     *
     * Holding them costs nothing. Step 4b of ToriRSServer_WorldLoginFinish
     * restates every non-zero transmitted varp in full precisely because the
     * loader writes player->varps[] directly and marks nothing, so the values
     * dropped here are sent a few lines later by the code that already exists
     * for exactly this reason.
     */
    if( player->session && player->session->reconnect )
        return;
    /*
     * VARP_SMALL's value is a single signed byte. Special attack energy is in
     * tenths of a percent, so a full bar is 1000 and would land as -24; the
     * bank's tab counters occupy bits 0..25 of their varp. The encoder is
     * chosen per value rather than per call site, so content never has to know
     * there are two packets.
     */
    value = ToriRSServer_Varp(player, varp);
    if( value >= -128 && value <= 127 )
        ToriRSServer_SendVarpSmall(player, varp, (int)value);
    else
        ToriRSServer_SendVarpLarge(player, varp, (int)value);
}

/*
 * A varp the engine also *keeps state for* has just been written.
 *
 * There are two ways a varp gets written and they used to have two different
 * sets of consequences. `ToriRSServer_WorldSetVarp` is the engine's own setter;
 * `SS_OP_POP_VARP` is `%varp = value` in a script, and it wrote
 * `player->varps[]` directly. Anything hanging off a varp therefore worked when
 * the engine set it and silently did nothing when content did — which is the
 * wrong way round, because content is where a varp is *supposed* to be written.
 *
 * `option_run` is the one that found it, and the symptom is worth recording
 * because it points nowhere near here: `::run` (engine setter) made the player
 * run, and clicking the run orb (content's `[if_button,orbs:runbutton]`, which
 * writes `%option_run`) lit the orb, transmitted the varp, and left the player
 * walking. Everything observable about the click was correct.
 *
 * Both writers call this, so a varp with an engine-side mirror cannot acquire
 * one that only half the writers honour. Keyed on the name, resolved from the
 * content pack, like every other id the engine addresses.
 */
static int g_carrier_writes;
static int g_carrier_write_last = -1;
/*
 * Which varps have already been reported, so each is named once.
 *
 * Every one of these writes is a content bug and the counter below still sees
 * all of them. The *report* is the problem: one unbuffered stderr write costs
 * about 6 ms on Windows (see `app_world_spawn_npc_now`), the embedded server
 * runs on the host's frame thread, and a varp written wholesale is written
 * wholesale on every tick that runs the script — `~player_combat_stat` writes
 * about thirty of them per swing. That turned one content bug into a 300 ms
 * tick, which is six dropped frames per attack. Reporting each varp once says
 * exactly as much and costs nothing after the first.
 */
/* Indexed by varp slot (ToriRSServer_VarpSlot). */
static uint8_t g_carrier_reported[TORIRSSERVER_VARP_SLOTS];

int
ToriRSServer_WorldCarrierWrites(int* out_last_varp)
{
    if( out_last_varp )
        *out_last_varp = g_carrier_write_last;
    return g_carrier_writes;
}

void
ToriRSServer_WorldCarrierWritesReset(void)
{
    g_carrier_writes = 0;
    g_carrier_write_last = -1;
    /* A fresh observation window wants to hear about the varps again — this is
     * what the selftest calls between scenarios. */
    memset(g_carrier_reported, 0, sizeof(g_carrier_reported));
}

/*
 * The runtime half of the carrier rule (docs/LOSTCITY_PORT_TRIAGE.md §7.5).
 *
 * sscompile refuses `%carrier = value` in a script, which covers content. It
 * cannot cover the other three writers — a `::` cheat, C, and a packet handler —
 * and CONTENT_ARCHITECTURE.md §8.2(d) is exactly about the end of a rule the
 * engine is left holding: *moving a rule to content leaves the engine holding
 * the other end of it, and the other end needs a test that fails when it is
 * dropped.* So the same fact is checked here, off the cache's own `basevar`
 * table, and the selftest asserts the count is zero.
 *
 * Three writes are not violations and are excluded by construction rather than
 * by a list: a varbit patch (which sets `ToriRSServer_VarbitPatching`), a varp
 * content declared `wholewrite=allow` for, and a varp nothing is based on.
 */
static void
check_carrier_write(
    int varp,
    int value)
{
    const struct ToriRSServerVarpDef* def;
    int bits;

    if( ToriRSServer_VarbitPatching() )
        return;
    bits = ToriRSServer_VarbitCarrierBits(varp);
    if( bits <= 0 )
        return;
    def = ToriRSServer_ContentVarp(varp);
    if( def && def->wholewrite_allowed )
        return;
    g_carrier_writes++;
    g_carrier_write_last = varp;
    if( ToriRSServer_VarpSlot(varp) >= 0 )
    {
        if( g_carrier_reported[ToriRSServer_VarpSlot(varp)] )
            return;
        g_carrier_reported[ToriRSServer_VarpSlot(varp)] = 1;
    }
    fprintf(stderr,
            "torirsserver: whole-varp write to varp %d (%s) = %d — %d varbit(s) are packed into "
            "it and this write destroys them; write the varbit, or declare "
            "`wholewrite=allow` on the varp\n",
            varp, ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_VARP, varp)
                      ? ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_VARP, varp)
                      : "?",
            value, bits);
}

static void
varp_side_effects(
    struct ToriRSServer* srv,
    int varp,
    int value)
{
    struct ToriRSServerPlayer* player = srv->active_player;

    check_carrier_write(varp, value);

    /*
     * `option_run` is not a variable the server merely reports — it is where
     * the run flag lives. Without this the engine kept its own `run_toggle` and
     * mirrored it *out* to the varp, so a write from the other direction
     * transmitted a lit orb and the player still walked.
     */
    if( varp == ToriRSServer_WorldVarp("varp_option_run") )
        player->run_toggle = value != 0;
}

void
ToriRSServer_WorldSetVarp(
    struct ToriRSServer* srv,
    int varp,
    int value)
{
    ToriRSServer_WorldSetVarpOn(srv, srv->active_player, varp, value);
}

/*
 * The same write on a NAMED player. See `ToriRSServer_VarbitSetOn` for why the
 * distinction exists at all: a script broadcasting to a hunted set is writing to
 * players who are not the one whose turn the server is taking.
 *
 * The side effects stay gated on the active player. They are engine state that
 * belongs to the turn being taken — `option_run` feeding `run_toggle` is the
 * shape — and applying them on behalf of a player the server is not currently
 * processing would move somebody else's run flag.
 */
void
ToriRSServer_WorldSetVarpOn(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int varp,
    int value)
{
    assert(player);
    if( ToriRSServer_VarpSlot(varp) < 0 || ToriRSServer_Varp(player, varp) == value )
        return;
    ToriRSServer_VarpPut(player, varp, value);
    ToriRSServer_WorldMarkVarp(player, varp);
    if( player == srv->active_player )
        varp_side_effects(srv, varp, value);
}

void
ToriRSServer_WorldVarpWritten(
    struct ToriRSServer* srv,
    int varp,
    int value)
{
    varp_side_effects(srv, varp, value);
}

void
ToriRSServer_WorldSetAttackStyle(
    struct ToriRSServer* srv,
    int style)
{
    ToriRSServer_WorldSetVarp(srv, attack_style_varp(), style);
}

void
ToriRSServer_WorldSetHome(
    int tile_x,
    int tile_z)
{
    g_home_x = tile_x;
    g_home_z = tile_z;
}

void
ToriRSServer_WorldSetTutorialHome(
    int tile_x,
    int tile_z)
{
    g_tutorial_home_x = tile_x;
    g_tutorial_home_z = tile_z;
}

/*
 * Where a character with no save file stands: Tutorial Island, not the world's
 * home tile.
 *
 * HERE, and not in `[login,_]`. A content-side `p_telejump` was the obvious
 * place and it breaks the invariant the suite states -- "[login] must not move
 * the player", written after `~gauntlet_login` spent two weeks teleporting
 * every account on the server into the Gauntlet lobby. Logging in is not an
 * event that relocates anybody; where a character STARTS is a different fact.
 * Doing it before the login scene preflight also means the first REBUILD is
 * built around the island rather than around Lumbridge and then corrected.
 *
 * `g_tutorial_home_*` equals `g_home_*` unless ToriRSServer_BootDefaults has run,
 * so a world that boots no config -- the selftest -- creates characters exactly
 * where it always did, and a world that wants no tutorial says so by setting
 * `TORIRSSERVER_TUTORIAL_HOME` to its home tile. Content decides what a new
 * character is GIVEN by asking whether it is standing on the island
 * (`~newplayer_setup`, player/newplayer.rs2); this decides only where.
 *
 * THE HOME-TILE GUARD IS NOT BELT AND BRACES. `ToriRSServer_WorldPlayerInit` puts
 * every fresh slot on the home tile and a real login never touches the coord
 * between there and here, so testing for it is exactly "nothing else has placed
 * this character". A caller that DOES place one first -- the login-rebuild
 * fixture logs a saved coord of 2495,5112 in with no save file behind it -- is
 * stating a position, and overwriting it would be this function deciding it
 * knew better.
 *
 * AN ADMIN ACCOUNT STARTS ON THE HOME TILE. Staff have no use for the island,
 * so their character is created where a world without a tutorial creates
 * everyone, and `~newplayer_setup` takes it from there exactly as it does for
 * that world: `%tutorial` recorded as complete, every side tab open, and no
 * kit. `account_admin`, not `staff_level` -- the scriptrun
 * harnesses give every session staff level 2, Tutorial Island's own test
 * among them.
 */

int32_t
ToriRSServer_WorldVarpDefault(int varp)
{
    /* A dense copy of the enum, rebuilt when the enum is not the one it was
     * made from: the save asks this for every varp. */
    /* Per thread: the host's pool serialises saves off the loop. */
    static _Thread_local const struct ToriRSServerEnumDef* s_from;
    static _Thread_local int s_from_count = -1;
    /* Indexed by varp slot. The cache is also keyed on the mapping it was built
     * under: a test that installs a new one gets the table rebuilt. */
    static _Thread_local int32_t s_table[TORIRSSERVER_VARP_SLOTS];
    static _Thread_local struct ToriRSServerIdSlots s_slots;
    const struct ToriRSServerEnumDef* defaults = ToriRSServer_ContentEnum("varp_defaults");
    const struct ToriRSServerIdSlots* slots = ToriRSServer_VarpSlots();

    assert(varp >= 0);
    (void)ToriRSServer_VarpSlotChecked(varp);
    /* A content tree without the table (a lane of its own) starts every varp
     * at 0, as the client does. */
    if( !defaults )
        return 0;
    if( defaults != s_from || defaults->count != s_from_count ||
        memcmp(&s_slots, slots, sizeof(s_slots)) != 0 )
    {
        memset(s_table, 0, sizeof(s_table));
        for( int i = 0; i < defaults->count; i++ )
        {
            int const key = ToriRSServer_VarpSlotChecked(defaults->values[i].key);

            s_table[key] = defaults->values[i].value;
        }
        s_from = defaults;
        s_from_count = defaults->count;
        s_slots = *slots;
    }
    return s_table[ToriRSServer_VarpSlotChecked(varp)];
}

void
ToriRSServer_WorldVarpDefaults(struct ToriRSServerPlayer* player)
{
    const struct ToriRSServerEnumDef* defaults = ToriRSServer_ContentEnum("varp_defaults");

    assert(player);
    if( !defaults )
        return;
    for( int i = 0; i < defaults->count; i++ )
    {
        int const varp = defaults->values[i].key;

        assert(varp >= 0);
        assert(ToriRSServer_VarpSlot(varp) >= 0);
        ToriRSServer_VarpPut(player, varp, defaults->values[i].value);
    }
}

void
ToriRSServer_WorldPlaceNewCharacter(struct ToriRSServerPlayer* player)
{
    assert(player);
    if( player->x != g_home_x || player->z != g_home_z || player->level != 0 )
        return;
    if( player->account_admin )
        return;
    if( player->x == g_tutorial_home_x && player->z == g_tutorial_home_z )
        return;
    player->x = g_tutorial_home_x;
    player->z = g_tutorial_home_z;
    /* The step-history fields `ToriRSServer_WorldPlayerInit` derived from the home
     * tile. Left behind they describe a walk that started on the other side of
     * the world, which the first PLAYER_INFO would try to encode as a step. */
    player->last_step_x = player->x - 1;
    player->last_step_z = player->z;
    player->follow_x = player->last_step_x;
    player->follow_z = player->last_step_z;
    player->place_dirty = 1;
}

/*
 * The scene window a player's movement and view are judged against: the pool
 * slot they hold (`scene_window`, shared with every player whose window has
 * the same origin; slot 0 is the root window, the world's boot anchor). A
 * player who holds none yet gets the never-built placeholder, which is what
 * `ToriRSServer_SceneWindowBuilt` then reports.
 */
struct ToriRSServerSceneWindow*
ToriRSServer_PlayerSceneWindow(const struct ToriRSServerPlayer* player)
{
    assert(player);
    if( player->scene_window <= 0 )
        return ToriRSServer_SceneWindowNone();
    return ToriRSServer_SceneWindowByIndex(player->scene_window);
}

/*
 * Say whose turn it is. The one place `active_player` is written.
 *
 * Every subsystem that still reaches `srv->active_player` — the scripts, the
 * bank, combat, the world map — is asking "who am I doing this for", and this is
 * the answer. The per-player phases call it as they iterate and the session
 * calls it before dispatching a packet, so the question always has one.
 *
 * It is also the one bind policy for scene windows: the acting player's own
 * window when they have one built, the root window otherwise (including
 * player == NULL — world logic with nobody acting runs against the root).
 * Everything that rebinds temporarily (the loc mirror, per-window reapply)
 * saves and restores around itself, so between calls the binding always
 * reflects the active player.
 */
void
ToriRSServer_WorldSetActive(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    srv->active_player = player;
    if( player && ToriRSServer_SceneWindowBuilt(ToriRSServer_PlayerSceneWindow(player)) )
        ToriRSServer_SceneBindWindow(ToriRSServer_PlayerSceneWindow(player));
    else
        ToriRSServer_SceneBindWindow(ToriRSServer_SceneWindowRoot());
}

/*
 * Take a pool slot and give it its session.
 *
 * Called by a host before ToriRSServer_WorldLogin, because the session exists as
 * soon as the handshake does and the world does not. Splitting it out is what
 * makes "a world with no client" (the selftest) and "a world with one" the same
 * code path with a NULL in one field.
 *
 * The slot is the pid, and slots are never reused while occupied nor compacted
 * when freed: the wire carries the index, so moving a player would rename them
 * to every client tracking them.
 *
 * "Never reused while occupied" is not the whole hazard, though — a pid freed
 * by a logout and handed straight back out to a new connection, both drained
 * from the same between-tick pass of the host's connection loop, could still
 * be reused before any observer's PLAYER_INFO had a chance to report the old
 * occupant gone. The `pending_free` check below is what closes that: see
 * `ToriRSServer_WorldPlayerFree` and docs/torirs_server_npc_slot_reap.md, which is the
 * npc-side writeup of the identical hazard.
 */
static struct ToriRSServerPlayer*
world_seat_player(
    struct ToriRSServer* srv,
    int pid,
    struct ToriRSServerSession* session)
{
    struct ToriRSServerPlayer* player = &srv->players[pid];
    uint32_t generation;

    /* The slot's last occupant must have left through BankShutdownPlayer
     * (WorldRemovePlayer does): the memset below would otherwise drop its
     * heap bank on the floor. */
    assert(!player->bank.slots);
    assert(!player->varps.ids);
    assert(!player->save_kept.lines);
    assert(!player->input_queue);
    generation = player->login_generation + 1;
    if( generation == 0 )
        generation = 1;
    /* Clears `pending_free` too. A queued free command for this slot is then
     * stale, and WorldPlayerReap already ignores one whose generation is not
     * the slot's. */
    memset(player, 0, sizeof(*player));
    player->active = 1;
    player->world = srv;
    player->pid = pid;
    player->login_generation = generation;
    /* Not fighting npc slot 0 and not walking to waypoint 0: the memset's 0
     * means both. WorldPlayerInit sets them again; a seat that is ticked before
     * it (a selftest's second player) used to walk a route nobody gave it, and
     * the only thing that stopped it was the engine's combat walker failing to
     * route to npc 0 and dropping the route on the way. */
    player->combat_target = -1;
    player->waypoint_index = -1;
    /* No dodge window, no dodge yet (a 0 would be tick 0's). */
    player->exact_yaw = -1;
    player->dodge_to_tick = -1;
    player->dodge_tick = -1;
    for( int i = 0; i < TORIRSSERVER_DODGE_ZONE_MAX; i++ )
        player->dodge_zones[i].to_tick = -1;
    player->session = session;
    /* A selftest player has no session (see `last_input_tick` below):
     * it logs in as the desktop client. */
    if( session )
    {
        player->client_type = session->client_type;
        player->platform_type = session->platform_type;
    }
    /* Logging in is input, and it has to be stated: the memset's 0 reads as
     * "idle since tick 0", so anyone joining a world older than
     * TORIRSSERVER_AFK_COMBAT_TICKS would arrive unable to fight. A slot with no
     * session has no client to time out — see `last_input_tick`. */
    player->last_input_tick =
        session ? (int32_t)srv->tick : TORIRSSERVER_INPUT_TICK_NEVER;
    /* The logout phase's clocks (PlayerLoading.ts: lastConnected and
     * lastResponse are the login tick), and the six-hour session's start. */
    player->last_response_tick = player->last_input_tick;
    player->last_connected_tick = player->last_input_tick;
    player->session_start_tick = player->last_input_tick;
    player->logout_reason = TORIRSSERVER_LOGOUT_REQUESTED;
    ToriRSServer_IfStateInit(&player->interfaces);
    if( pid >= srv->player_count )
        srv->player_count = pid + 1;
    ToriRSServer_WorldSetActive(srv, player);
    /* A new client in this seat has been told nothing about halted zones. */
    if( session && srv->debug )
        ToriRSServer_DebugPlayerConnected(srv, pid);
    return player;
}

/*
 * Seat a login in one particular slot: the one a reconnecting client already
 * believes it is.
 *
 * RECONNECT_OK carries no index, so the client keeps the one its previous
 * session was told, and a character handed back anywhere else has its own
 * player-info keyed on a stranger. The slot may still be `pending_free` from
 * the logout this reconnect is undoing -- deliberately allowed: the deferral
 * exists so nobody ELSE inherits a pid that observers still track, and every
 * holder of a player reference checks `login_generation`, which the seat bumps.
 */
struct ToriRSServerPlayer*
ToriRSServer_WorldAddPlayerAt(
    struct ToriRSServer* srv,
    struct ToriRSServerSession* session,
    int pid)
{
    assert(srv);
    assert(pid >= 0);
    assert(pid < TORIRSSERVER_PLAYER_MAX);
    assert(!srv->players[pid].active);
    return world_seat_player(srv, pid, session);
}

struct ToriRSServerPlayer*
ToriRSServer_WorldAddPlayer(
    struct ToriRSServer* srv,
    struct ToriRSServerSession* session)
{
    for( int i = 0; i < TORIRSSERVER_PLAYER_MAX; i++ )
    {
        struct ToriRSServerPlayer* player = &srv->players[i];

        if( player->active || player->pending_free )
            continue;
        return world_seat_player(srv, i, session);
    }

    /* Full. Refusing loudly is the only honest answer: silently overwriting
     * players[0] is what an implicit "the primary player" would have done. */
    fprintf(stderr, "torirsserver: the world is full (%d players); refusing the connection\n",
            TORIRSSERVER_PLAYER_MAX);
    return NULL;
}

/*
 * The despawn choke point for players. See docs/torirs_server_npc_slot_reap.md and
 * `ToriRSServer_WorldNpcFree`, whose comment this mirrors exactly — the only
 * difference is scale (one call site instead of five, `TORIRSSERVER_PLAYER_MAX`
 * instead of `TORIRSSERVER_NPC_MAX`).
 *
 * `active` still clears immediately — same-tick logic (friends lookups,
 * `ToriRSServer_WorldSetActive` bookkeeping, the caller's own use of the player
 * it is tearing down) has to keep seeing this pid as gone right away. What's
 * deferred is only the pid's ELIGIBILITY for `ToriRSServer_WorldAddPlayer`'s
 * free-slot scan, until `ToriRSServer_WorldPlayerReap` drains the queue — once
 * per tick, after every player's PLAYER_INFO for this tick has already gone
 * out.
 */
void
ToriRSServer_WorldPlayerFree(
    struct ToriRSServer* srv,
    int pid)
{
    struct ToriRSServerPlayer* player;

    assert(srv);
    if( pid < 0 || pid >= TORIRSSERVER_PLAYER_MAX )
        return;
    player = &srv->players[pid];
    if( !player->active )
        return; /* already gone (or already queued) — do not double-queue */

    player->active = 0;
    player->pending_free = 1;
    /* The bank is heap memory and the next seat memsets the slot: a free
     * that left it (every direct caller but WorldRemovePlayer, which saves
     * and releases first) dropped it on the floor. Idempotent. */
    ToriRSServer_BankShutdownPlayer(player);
    ToriRSServer_VarpsFree(&player->varps);
    ToriRSServer_SaveKeptFree(&player->save_kept);
    ToriRSServer_WorldInputFree(player);

    if( srv->player_free_queue_count < TORIRSSERVER_PLAYER_MAX )
    {
        struct ToriRSServerPlayerFreeCmd* cmd =
            &srv->player_free_queue[srv->player_free_queue_count++];
        cmd->pid = pid;
        cmd->generation = player->login_generation;
    }
    /* No overflow branch: sized to TORIRSSERVER_PLAYER_MAX and at most one command
     * per currently-active player can ever be pending between reaps. */

    /* The pid's scene window goes back with the slot, HERE at the choke point
     * rather than only in ToriRSServer_WorldRemovePlayer: maybe_rebuild builds
     * a window for every active player, and pids are reused, so a window left
     * built would hand the next login into this slot a fully stamped 104x104
     * of somebody else's map. Release also rebinds the root window if this
     * one happened to be bound. Then let the static-npc roster retire spawns
     * that only this window's centre kept in range. */
    world_player_window_drop(srv, player);
    world_static_npcs_sync(srv);
}

/*
 * Once per tick, from phase_cleanup, after every player's PLAYER_INFO for
 * this tick has already gone out. Mirrors ToriRSServer_WorldNpcReap exactly.
 */
void
ToriRSServer_WorldPlayerReap(struct ToriRSServer* srv)
{
    assert(srv);
    for( int i = 0; i < srv->player_free_queue_count; i++ )
    {
        struct ToriRSServerPlayerFreeCmd* cmd = &srv->player_free_queue[i];
        struct ToriRSServerPlayer* player = &srv->players[cmd->pid];

        if( player->login_generation == cmd->generation )
            player->pending_free = 0;
    }
    srv->player_free_queue_count = 0;
}


/*
 * `[logout]`, once per session, as the active player.
 *
 * The reference puts it in the logout phase -- `World.ts:780`,
 * `getByTriggerSpecific(LOGOUT, -1, -1)` with a protected active player,
 * immediately before `removePlayer` -- and its content
 * (`login_logout/logout.rs2`) is a list of per-feature teardowns:
 * `~duel_arena_logout`, `~castlewars_logout`, the follower, the skull, a
 * minigame's arena. phase_logouts runs it there, on the tick the logout goes
 * ahead: from then on the player is not valid (ToriRSServer_PlayerIsValid), so
 * an arena left standing until the host's teardown a tick later would run its
 * npcs' scripts with nobody to find (the Inferno's and the Fight Cave's
 * `*_bind_player` stop on exactly that).
 *
 * ToriRSServer_WorldRemovePlayer runs it too, for the removals that had no
 * logout phase -- a socket that vanished mid-encounter, the shutdown backstop,
 * the control link -- and the flag keeps it to once.
 *
 * A logout script that suspends is dropped rather than parked, because the
 * slot it would park on is about to be reused.
 */
static void
world_run_logout_trigger(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    struct ToriRSServerPlayer* was_active = srv->active_player;

    assert(player);
    if( player->logout_trigger_ran )
        return;
    player->logout_trigger_ran = 1;
    /* Session-local mechanic state must not reach [logout]. */
    player->action_locked = 0;
    ToriRSServer_WorldSetActive(srv, player);
    ToriRSServer_ScriptsRunTriggerSpecific(srv, SS_TRIGGER_LOGOUT, -1, -1, -1);
    if( player->active_script )
    {
        fprintf(stderr,
                "torirsserver: [logout] suspended for %s; dropping the parked "
                "script — a logout cannot wait for it\n",
                player->display_name);
        ToriRSServer_ScriptsReleaseState(srv, player->active_script);
    }
    ToriRSServer_WorldSetActive(srv, was_active == player ? NULL : was_active);
}

void
ToriRSServer_WorldRemovePlayer(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    int64_t name37;
    char display_name[sizeof(player->display_name)];
    char account_name[sizeof(player->account_name)];

    assert(player);
    if( !player->active )
        return;
    /* The client is gone; nothing after this reaches it, so nothing after this
     * is recorded. Parked, not closed: a reconnect continues the file. */
    ToriRSServer_RecordingPark(player);
    /* Session-local mechanic state must not reach [logout] or a reused slot. */
    player->action_locked = 0;
    name37 = player->name37;
    /* Copied, not aliased: the slot this points into is reused by the next
     * login and the notification below runs after the slot has been released. */
    snprintf(display_name, sizeof(display_name), "%s", player->display_name);
    snprintf(account_name, sizeof(account_name), "%s", player->account_name);

    /* What this session's wire refused, before the slot is reused. */
    {
        char title[96];

        snprintf(title, sizeof(title), "session '%s' ended", display_name);
        ToriRSServer_WireDropTablePrint(srv->wire ? srv->wire : ToriRSServer_WireDefault(), title,
                                        player->wire_drops);
        memset(player->wire_drops, 0, sizeof(player->wire_drops));
    }

    /*
     * `[logout]` (world_run_logout_trigger: in the logout phase when there was
     * one), and it runs *above* the save on purpose: a logout script's whole
     * job may be to *move* the player. A run that ends inside a map instance
     * has to leave a saved coord that is still map when the reservation goes
     * back to the pool. Save first and the character is stored standing on
     * void.
     *
     * The deferral is not here: a logout the player or the idle clock asked
     * for has already waited for `p_preventlogout` and its queues in the
     * logout phase (phase_logouts) before its session was ended. What reaches
     * this without that wait -- a lost link, a shutdown, the control link, a
     * login whose burst never finished -- does not wait.
     */
    world_run_logout_trigger(srv, player);
    /* A logout script may itself touch encounter state; the disconnected slot
     * still leaves unlocked regardless. */
    player->action_locked = 0;

    /* A vessel owns its pinned deck and all riders. Handle that lifecycle
     * before generic instance teardown and before the reusable pid is freed. */
    ToriRSServer_VesselLogout(srv, player);

    /*
     * The instance this session was standing in, released by default.
     *
     * This runs AFTER `[logout]` so content still gets first refusal: a script
     * that wants the square kept — a raid whose party is still inside — moves
     * the player out of it, and this then finds nobody there and does nothing.
     * What it will not do is leave a reservation alive because nobody
     * remembered to free it.
     *
     * Engine rather than content on purpose: which square is reserved, and for
     * how long, is bookkeeping about the simulation (PORTING_GUIDE §2.3's short
     * list) rather than a rule about the game. The *policy* — who may keep one
     * open, and for how long — stays content's, and this is the floor beneath
     * it, not a decision instead of it.
     *
     * A LINGERING instance is deliberately left whole, npcs included. The
     * linger clock (`world_mapinstance_linger`) owns its lifetime now: for the
     * linger window the character's saved coord is real map they can log back
     * into, content restarts the encounter from `[login]`, and the window
     * closing hands everything back through the same
     * `ToriRSServer_WorldMapInstanceFree` this used to call immediately. Only an
     * instance content opted OUT of linger (`map_instance_setlinger(h, 0)`)
     * still gets the immediate release, because for that one nothing else ever
     * will.
     *
     * In the immediate-release case npcs go with it. `map_instance_free`
     * deliberately leaves them and only counts them, because a content
     * teardown knows whose they are; a logout does not, and the pool re-issues
     * a released square immediately, so leaving them is how the next session
     * finds somebody else's boss already in the arena.
     */
    {
        int handle = ToriRSServer_MapInstanceFind(player->x, player->z);

        if( handle && ToriRSServer_MapInstanceLinger(handle) > 0 )
        {
            /* The leaving player IS proof of occupancy. The linger clock only
             * observes players once per tick, so a session that entered and
             * dropped inside one tick would otherwise leave `occupied_ever`
             * unset and the reservation unreclaimable forever. */
            ToriRSServer_MapInstanceLingerTick(handle, 1);
            if( getenv("TORIRSSERVER_VERBOSE") )
                fprintf(stderr,
                        "torirsserver: %s logged out inside map instance %d; leaving it "
                        "to linger\n",
                        display_name, handle);
        }
        else if( handle )
        {
            int others = 0;

            for( int i = 0; i < srv->player_count; i++ )
            {
                struct ToriRSServerPlayer* other = &srv->players[i];

                if( !other->active || other == player )
                    continue;
                if( ToriRSServer_MapInstanceFind(other->x, other->z) == handle )
                    others++;
            }
            if( others == 0 )
            {
                int cleared = 0;

                for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
                {
                    if( srv->npcs[i].active &&
                        ToriRSServer_MapInstanceFind(srv->npcs[i].x, srv->npcs[i].z) == handle )
                    {
                        /* The ordinary NPC_INFO remove — the same thing
                         * `npc_del` and a death do. See
                         * docs/torirs_server_npc_slot_reap.md for why this queues
                         * rather than clearing `active` directly. */
                        ToriRSServer_WorldNpcFree(srv, i);
                        cleared++;
                    }
                }
                ToriRSServer_WorldMapInstanceFree(srv, handle);
                if( getenv("TORIRSSERVER_VERBOSE") )
                    fprintf(stderr,
                            "torirsserver: %s logged out inside map instance %d; released it "
                            "and %d npc(s)\n",
                            display_name, handle, cleared);
            }
        }
    }

    /* `npc_setowner` binds a runtime actor to this login generation. Anything
     * still bound after feature-specific logout and instance teardown is an
     * abandoned private encounter actor; leaving it active makes it invisible
     * to every future login while still consuming a world slot. */
    for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
    {
        if( srv->npcs[i].active && ToriRSServer_WorldNpcOwner(srv, &srv->npcs[i]) == player )
            ToriRSServer_WorldNpcFree(srv, i);
    }

    /*
     * Tip-jar Setup may request that both balances move to the bank on logout.
     * This has to run here rather than in RuneScript: disconnect has no player
     * script turn, and the bank and durable POH record must enter the same save.
     * Each currency is all-or-nothing, so a full bank leaves that balance in
     * the jar instead of spilling or truncating it.
     *
     * https://oldschool.runescape.wiki/w/Tip_jar#Behaviour
     */
    if( player->poh.tip_auto_bank )
    {
        struct ToriRSServerContainer* bank =
            ToriRSServer_ContainerResolve(srv, player, ToriRSServer_Ids()->inv_bank);
        int coins = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_OBJ, "coins");
        int platinum = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_OBJ, "platinum");

        if( bank && player->poh.tip_coins > 0 && coins >= 0 &&
            ToriRSServer_ContainerAdd(bank, coins, player->poh.tip_coins, 1) ==
                player->poh.tip_coins )
            player->poh.tip_coins = 0;
        if( bank && player->poh.tip_platinum > 0 && platinum >= 0 &&
            ToriRSServer_ContainerAdd(bank, platinum, player->poh.tip_platinum, 1) ==
                player->poh.tip_platinum )
            player->poh.tip_platinum = 0;
    }

    /* RuneScript player_uid is a reusable pid + 1. A reservation may outlive
     * its host once social POHs allow guests to remain, so erase the binding
     * before this slot can be assigned to an unrelated login. Guests then see
     * an unavailable owner instead of crediting that new player.
     *
     * https://oldschool.runescape.wiki/w/Tip_jar#Behaviour
     */
    ToriRSServer_MapInstanceClearOwner(player->pid + 1);

    /*
     * Write the save first, while the player is still whole.
     *
     * Everything below this line takes something away — the bank is freed, the
     * slot is released, the friend service is told the name is gone — so a save
     * anywhere else in this function saves a partly demolished character. The
     * bank in particular is heap-allocated and `ToriRSServer_SavePlayer` walks it.
     *
     * This is the only logout path either host has: the socket server calls it
     * when the session dies and the embed host calls it when a client
     * disconnects, so both get persistence from one call.
     */
    ToriRSServer_SavePlayer(player, ToriRSServer_SavePath(account_name));
    /* The hiscores server (torirs_server_hiscoreslog.h): the stats as just
     * saved, and the session. Only for a session whose login finished -- one
     * dropped while its scene was still loading never queued its login, and
     * its stats are not loaded yet: a logout of zeros would read as
     * everything lost. */
    if( srv->hiscores_log && !player->login_scene_pending )
        ToriRSServer_HiscoresLogLogout(srv->hiscores_log, player, (long long)time(NULL));

    /*
     * The bank is heap-allocated per player, so a logout that only cleared
     * `active` would leak it — and the next player into this slot would inherit
     * the pointer through the memset in ToriRSServer_WorldAddPlayer.
     */
    ToriRSServer_BankShutdownPlayer(player);
    /* Same argument for every other container this player accumulated: the
     * registry calloc'd them, and the memset in ToriRSServer_WorldAddPlayer would
     * otherwise hand the next player into this slot a pointer to them. */
    ToriRSServer_ContainerShutdownPlayer(player);
    /* And the varp map, after the save above has read it. */
    ToriRSServer_VarpsFree(&player->varps);
    ToriRSServer_SaveKeptFree(&player->save_kept);
    ToriRSServer_WorldInputFree(player);
    /*
     * The friend service is told before the slot goes, because it is keyed by
     * name and the name is about to be unreachable. Only presence is dropped —
     * the lists stay, which is what lets a follower still see this name in
     * their panel with "Offline" beside it. The reference does the same thing
     * from `World.removePlayer` (World.ts:1590).
     */
    /* Out of any friends-chat channel while the name still reads online, so
     * the members' SINGLEUSER delete names this world. */
    ToriRSServer_FriendchatLogout(player);
    ToriRSServer_FriendsLogout(player->name37);
    player_set_occupancy(player, 0);
    /* The pid's scene window is released inside ToriRSServer_WorldPlayerFree
     * below — the despawn choke point every teardown path goes through, this
     * one included. Occupancy came out first (line above) so no other window
     * is left holding this player's stamp when the window goes. */
    /*
     * Out of the ZoneMap, both ends, BEFORE `active` clears.
     *
     * A pid is a pool index and the pool is reused, so a subscription left
     * behind is not merely stale — it is a subscription the *next* person to
     * log into this slot inherits, to zones they have never been near, with
     * whatever entities those zones hold already in their area. Both halves
     * have to go: the zones' subscriber lists hold this pid, and the player's
     * own filing holds them.
     *
     * That ZoneMap fix does not, by itself, protect PLAYER_INFO: a pid handed
     * straight back out to a new login before every observer's PLAYER_INFO has
     * reported this one gone would still read, to them, as the departed player
     * continuing. `ToriRSServer_WorldPlayerFree` is what closes that — see its
     * own comment and docs/torirs_server_npc_slot_reap.md.
     */
    ToriRSServer_PlayerzonemapClear(player);
    ToriRSServer_WorldPlayerFree(srv, player->pid);
    ToriRSServer_ZonePlayerRefile(srv, player->pid);
    player->session = NULL;
    /* Everyone else is holding this pid. Clearing `active` is what the next
     * PLAYER_INFO reads to retire it; nothing has to be sent from here. */
    if( srv->active_player == player )
        ToriRSServer_WorldSetActive(srv, NULL);
    /* `player_count` is a high-water mark, and it only shrinks when the tail of
     * the pool is empty — an interior hole has to stay iterated over. */
    while( srv->player_count > 0 && !srv->players[srv->player_count - 1].active )
        srv->player_count--;

    /*
     * Now that the slot is gone, tell the followers — the reference's
     * `broadcastWorldToFollowers` after `player_logout` (FriendServer.ts:159).
     *
     * After, not before, on purpose: the broadcast asks "is this name online",
     * and while the slot is still active the answer would be yes and every
     * follower would be told the world of a player who has just left. It also
     * has to come after `ToriRSServer_FriendsLogout`, which is what makes
     * `ToriRSServer_FriendsWorld` answer 0.
     */
    social_broadcast_to_followers(srv, name37);
    social_notify_followers(srv, name37, display_name,
                            SS_TRIGGER_FRIENDLOGOUT);
}

/*
 * The name the session collected at login.
 *
 * Separate from ToriRSServer_WorldPlayerInit, and called after it, because that
 * function memsets the player — a name written before it is a name erased by it.
 * This is the whole of why `displayname` used to come back empty.
 */
void
ToriRSServer_WorldSetDisplayName(
    struct ToriRSServerPlayer* player,
    const char* name)
{
    assert(name);
    if( !name[0] )
        return;
    snprintf(player->account_name, sizeof(player->account_name), "%s", name);
    snprintf(player->display_name, sizeof(player->display_name), "%s", name);
    /* The base-37 form is derived from the display name, here, after the load
     * and in ToriRSServer_WorldChangeDisplayName, and nowhere else: it is the
     * key the friend service files this player under, and two places packing
     * it are two places that can disagree about what this player is called. */
    player->name37 = (int64_t)strtobase37(player->display_name);
}

/* Do two names save under the same file name? `Zezima`, `zezima` and
 * `ze zima`/`ze_zima` are one account, so they are one display name too. */
static int
display_name_same(
    const char* a,
    const char* b)
{
    char ka[64];
    char kb[64];

    ToriRSServer_SaveFileName(a, ka, sizeof(ka));
    ToriRSServer_SaveFileName(b, kb, sizeof(kb));
    return ka[0] && strcmp(ka, kb) == 0;
}

enum ToriRSServerDisplayNameCheck
ToriRSServer_WorldDisplayNameCheck(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    const char* name)
{
    char owner[64];
    char account_key[64];

    assert(srv);
    assert(player);
    assert(name);
    if( ToriRSServer_AuthNameProblem(name) )
        return TORIRSSERVER_DISPLAYNAME_INVALID;
    if( display_name_same(name, player->account_name) ||
        display_name_same(name, player->display_name) )
        return TORIRSSERVER_DISPLAYNAME_AVAILABLE;
    /* Online first: a new character has no save until it logs out, and shows
     * its login name all the same. */
    for( int i = 0; i < srv->player_count; i++ )
    {
        const struct ToriRSServerPlayer* other = &srv->players[i];

        if( !other->active || other == player )
            continue;
        if( display_name_same(name, other->account_name) ||
            display_name_same(name, other->display_name) )
            return TORIRSSERVER_DISPLAYNAME_TAKEN;
    }
    ToriRSServer_SaveFileName(player->account_name, account_key, sizeof(account_key));
    if( ToriRSServer_DisplayNameOwner(name, owner, sizeof(owner)) && strcmp(owner, account_key) != 0 )
        return TORIRSSERVER_DISPLAYNAME_TAKEN;
    return TORIRSSERVER_DISPLAYNAME_AVAILABLE;
}

int
ToriRSServer_WorldChangeDisplayName(
    struct ToriRSServer* srv,
    const char* name)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    char old_name[sizeof(player->display_name)];
    int64_t new37;

    assert(player);
    assert(name);
    if( ToriRSServer_WorldDisplayNameCheck(srv, player, name) != TORIRSSERVER_DISPLAYNAME_AVAILABLE )
        return 0;
    if( !ToriRSServer_DisplayNameClaim(name, player->account_name) )
        return 0;
    new37 = (int64_t)strtobase37(name);
    ToriRSServer_FriendchatRename(player->name37, new37);
    if( !ToriRSServer_FriendsRename(player->name37, new37) )
    {
        if( !display_name_same(name, player->account_name) )
            ToriRSServer_DisplayNameRelease(name, player->account_name);
        return 0;
    }
    ToriRSServer_FriendsSetDisplayName(new37, name);
    snprintf(old_name, sizeof(old_name), "%s", player->display_name);
    snprintf(player->display_name, sizeof(player->display_name), "%s", name);
    player->name37 = new37;
    social_announce_rename(srv, new37);
    if( !display_name_same(old_name, name) && !display_name_same(old_name, player->account_name) )
        ToriRSServer_DisplayNameRelease(old_name, player->account_name);
    player->masks |= TORIRSSERVER_PMASK_APPEARANCE;
    ToriRSServer_SavePlayer(player, ToriRSServer_SavePath(player->account_name));
    return 1;
}

int
ToriRSServer_PlayerMayCheat(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player)
{
    assert(srv);
    assert(player);
    return !srv->check_passwords || player->account_admin || player->staff_level >= 2;
}

/*
 * Build the world. Runs once per world, however many players log in.
 *
 * The guard is not an optimisation. Re-running this on a second login would
 * respawn the npc roster on top of itself, return every taken ground spawn,
 * rebuild the scene under the first player and reset the tick counter — none of
 * which is visible as a crash, all of which is visible as the world lurching
 * whenever somebody connects.
 */
void
ToriRSServer_WorldInit(
    struct ToriRSServer* srv,
    int zone_x,
    int zone_z)
{
    if( srv->world_built )
    {
        if( srv->verbose )
            fprintf(stderr, "torirsserver: world already built; leaving it alone\n");
        return;
    }
    srv->world_built = 1;
    /* Already loaded at boot by a socket server or an embed; a scriptrun or
     * the selftest builds its world here. */
    ToriRSServer_LogoutClocksLoad(srv);

    srv->zone_x = zone_x;
    srv->zone_z = zone_z;
    srv->world_random.engine = 0x5eed1234u;
    srv->world_random.seeded = 1;
    srv->tick = 0;
    /* Before WorldBuildEntities: the boot spawns are seeded with it too. */
    srv->npc_run_seed = npc_run_seed_from_env();

    /* Collision before anything is placed: a spawn on a blocked tile is worth
     * knowing about, and the walk helpers consult the scene from their first
     * call. Every square that loads from here on is told to this world. */
    ToriRSServer_SceneSetSquareHook(world_square_loaded, srv);
    ToriRSServer_WorldSceneRebuild(srv);

    ToriRSServer_WorldBuildEntities(srv);
}

void
ToriRSServer_WorldReset(struct ToriRSServer* srv)
{
    srv->world_built = 0;
    /* Every scene window is the world's: the selftest runs many worlds in one
     * process, and a player window left built here would hand the next world's
     * first login a stamped 104x104 of the previous world's map. The next
     * WorldInit rebuilds the root; the player windows must start unbuilt. This
     * also rebinds the root, so no dangling preference survives the reset. */
    for( int i = ToriRSServer_SceneWindowTop() - 1; i >= 0; i-- )
        ToriRSServer_SceneWindowRelease(ToriRSServer_SceneWindowPeek(i));
    /* And the squares they held: the next world's are built from its own
     * ZoneMap, not this one's. */
    ToriRSServer_SceneSquaresDropUnheld();
    /* The windows are gone, so no player's placement survives either: a stale
     * attempt flag would make maybe_rebuild skip the next world's first
     * build for any player kept across the reset. */
    for( int i = 0; i < srv->player_count; i++ )
    {
        srv->players[i].scene_build_attempted = 0;
        /* The pool was just released whole: nobody holds a slot now. */
        srv->players[i].scene_window = 0;
    }
    /* The ZoneMap is the world's memory of every runtime loc change and of
     * where every entity stands, so a world that is being thrown away has to
     * throw it away too — the selftest runs many worlds in one process, and a
     * surviving map would replay the previous world's doors into the next
     * one's. */
    ToriRSServer_ZoneFree(srv);
    /* Instance handles are the world's too: the selftest runs many worlds in one
     * process, and a surviving allocation would both leak its map squares out of
     * the pool and leave the next world's scene reading a previous world's
     * descriptors. */
    ToriRSServer_MapInstanceReset();
    /* Vessels hold instance handles, and the reset above just tore every
     * reservation down — a surviving vessel would sail on carrying a handle
     * the next world reissues to somebody else's POH. */
    memset(srv->vessels, 0, sizeof(srv->vessels));
    srv->vessel_count = 0;
    srv->npc_slot_max = 0;
    /* The roster's marks are the world's too, and for the same reason: the next
     * world's `ToriRSServer_WorldBuildEntities` memsets the npc pool, so a
     * surviving "already standing" byte would leave that spawn permanently
     * unrealised — an npc missing from a world for no reason anything logs. */
    srv->static_spawns_live = 0;
    srv->static_npcs_live = 0;
    world_static_npcs_reset();
    /* A log of a world being thrown away would describe the next one's slots
     * with the last one's rows. */
    if( ToriRSServer_TicklogEnabled(srv) )
        ToriRSServer_TicklogDisable();
}

/*
 * Reset one player to a newly-created character.
 *
 * Everything here used to be the tail of ToriRSServer_WorldInit, which is what made
 * a login and a world build the same event.
 */
void
ToriRSServer_WorldPlayerInit(struct ToriRSServerPlayer* player)
{
    /* The bank owns a heap allocation, and the memset below is what would
     * otherwise lose the pointer to it — a re-init (which the selftest does)
     * has to release the old container before the struct is cleared. */
    ToriRSServer_BankShutdownPlayer(player);
    ToriRSServer_ContainerShutdownPlayer(player);
    ToriRSServer_VarpsFree(&player->varps);
    ToriRSServer_SaveKeptFree(&player->save_kept);
    ToriRSServer_WorldInputFree(player);

    /*
     * The memset clears the *game* state, not the player's identity.
     *
     * `world`, `session`, `pid` and `active` are set by
     * ToriRSServer_WorldAddPlayer before this runs — the session exists as soon as
     * the handshake does, and the world does not — so they are saved across the
     * clear. Losing `session` here leaves a logged-in player the encoders
     * silently write nothing for; losing `world` crashes the first encoder that
     * reaches through it. Neither is a compile error.
     */
    {
        struct ToriRSServer* world = player->world;
        struct ToriRSServerSession* session = player->session;
        int pid = player->pid;
        uint32_t login_generation = player->login_generation;

        memset(player, 0, sizeof(*player));
        player->world = world;
        player->session = session;
        player->pid = pid;
        player->login_generation = login_generation;
        player->active = 1;
        player->exact_yaw = -1;
        player->dodge_to_tick = -1;
        player->dodge_tick = -1;
        for( int i = 0; i < TORIRSSERVER_DODGE_ZONE_MAX; i++ )
            player->dodge_zones[i].to_tick = -1;
        if( session )
        {
            player->client_type = session->client_type;
            player->platform_type = session->platform_type;
        }
        /*
         * The input clock, as world_seat_player stamps it -- again, because
         * the memset above wiped that stamp. Left at 0 it read as "idle since
         * tick 0": in a world older than the idle clock every login was
         * already past it (the idle logout removed the player on its first
         * tick, test-torirsserver-host-reattach), and past
         * TORIRSSERVER_AFK_COMBAT_TICKS it arrived unable to fight until its
         * first click. No session: no client to time out.
         */
        player->last_input_tick =
            session && world ? (int32_t)world->tick : TORIRSSERVER_INPUT_TICK_NEVER;
        /* And the logout phase's three clocks with it, as world_seat_player
         * stamps them. The memset left them at 0, which is not NEVER: a player
         * with no session read as "connection lost since tick 0" and was
         * idle-logged-out at world tick logout_no_connection_ticks (the
         * selftest's player, mid-conversation), and a real login to a world
         * older than TORIRSSERVER_SESSION_LIMIT_TICKS was a six-hour session
         * on its first tick. */
        player->last_response_tick = player->last_input_tick;
        player->last_connected_tick = player->last_input_tick;
        player->session_start_tick = player->last_input_tick;
        ToriRSServer_IfStateInit(&player->interfaces);
    }
    /* On the home tile, not in the middle of the scene: the scene is 104 tiles
     * of whatever the origin zone happens to cover, and standing in the middle
     * of it puts you somewhere arbitrary. */
    player->x = g_home_x;
    player->z = g_home_z;
    player->combat_target = -1;
    player->level = 0;
    player->last_step_x = player->x - 1;
    player->last_step_z = player->z;
    player->follow_x = player->last_step_x;
    player->follow_z = player->last_step_z;
    player->waypoint_index = -1;
    player->walktrigger = -1;
    player_set_occupancy(player, 1);
    /* Same reason as the npc's: 0 is a sequence id, and the priority gate reads
     * this as the animation already queued for the tick. */
    player->anim_id = -1;
    /*
     * -1 at every wear position, which is "no character has been designed yet"
     * and NOT "bald": idk 0 is a real kit, so a memset's 0 would freeze every
     * new player's hair to `hair0` and make `player/configs/appearance.enum`
     * unreadable. The encoder falls through to that enum for any -1.
     *
     * The five design colours need no sentinel and get none — 0 is the first
     * entry of each palette and is the default face, which is what the memset
     * above already left.
     */
    for( int i = 0; i < TORIRSSERVER_APPEARANCE_SLOTS; i++ )
        player->appearance_kit[i] = -1;
    /* Unarmed human_* appearance seqs — same ids put_appearance used to
     * hardcode. Content's ~update_bas replaces them when a weapon is worn. */
    player->readyanim = 808;
    player->turnanim = 823;
    player->walkanim = 819;
    player->walkanim_b = 820;
    player->walkanim_l = 821;
    player->walkanim_r = 822;
    player->runanim = 824;
    player->transmog_npc = -1;
    player->face_entity = -1;
    /* LostCity targetX/Z sentinel: memset leaves 0, which is a real half-tile
     * face point (scene origin), so reorient would fire a spurious FACE_COORD. */
    player->face_target_x = -1;
    player->face_target_z = -1;
    player->face_square_tick = -1;
    /* -1, not the memset's 0, because 0 is a real obj id and a real backpack
     * slot: a script reading `last_useitem` outside a use-on must get a sentinel
     * rather than "the player used a Dwarf remains on it". `Player.ts:371-374`
     * declares all four `last_*` item fields -1; the two above these are left at
     * 0, which is a divergence this stage found rather than one it made. */
    player->last_useitem = -1;
    player->last_useslot = -1;
    player->last_subop = -1;
    /*
     * The two `updateMap` latches. -1 is what makes login fire `[zone]` and
     * `[mapzone]` with no `[zoneexit]`/`[mapzoneexit]` before them — the
     * reference gets the same from a fresh `Player` object and never resets
     * these fields anywhere, `cleanup()` included. A memset's 0 would be a real
     * map square (the south-west corner) and would fire an exit for a place the
     * player has never been.
     */
    player->last_zone_level = -1;
    player->last_zone_x = -1;
    player->last_zone_z = -1;
    player->last_map_x = -1;
    player->music_track = -1;
    player->music_hold_until = -1;
    player->music_region_pending = 0;
    player->music_area_plus1 = 0;
    player->music_end_tick = -1;
    player->music_end_row = -1;
    player->music_replay_tick = -1;
    player->music_replay_row = -1;
    player->music_jingle_start_tick = -1;
    player->music_jingle_end_tick = -1;
    player->music_jingle_prev_end_tick = -1;
    player->music_region_song = -1;
    player->ambient_scape = -1;
    player->ambient_script_map_x = -1;
    player->ambient_script_map_z = -1;
    player->last_map_z = -1;
    /* A memset leaves `zone_index` at 0, which is a real zone. This is what
     * makes the first flush compute an active window rather than believe the
     * player has been standing in the south-west corner of the map. */
    ToriRSServer_ZonePlayerReset(player);

    /*
     * Level 1 in everything, which is the *floor* rather than a starting state:
     * a stat of level 0 is not a weak character, it is an invalid one, and the
     * memset above would produce twenty-three of them. The reference draws the
     * line in the same place — `PlayerLoading.load()`'s `baseLevels[i] = 1` is
     * engine-side too.
     *
     * Which skills a new character starts *above* the floor is content's, and
     * says so in `[proc,newplayer_stats]` (player/newplayer.rs2): hitpoints at
     * 10, via the xp that means it.
     */
    for( int stat = 0; stat < TORIRSSERVER_STAT_COUNT; stat++ )
    {
        player->stat_level[stat] = 1;
        player->stat_boosted[stat] = 1;
        player->stat_xp_tenths[stat] = 0;
    }
    /* memset left hitpoints at 0; sync copies hitpoints → boosted, so without
     * this the floor becomes 0/0 and the first damage event is a death. */
    player->hitpoints = player->stat_boosted[TORIRSSERVER_STAT_HITPOINTS];
    ToriRSServer_CombatSyncHitpoints(player);

    /* Gate D / headless captures share this process (EMBED_SERVER). A level-3
     * login into Karamja dies to snakes and Harpies before TORIRS_NET_CHEAT
     * runs, and the named BMP is Lumbridge. Godmode is the default whenever
     * a capture dump or TORIRSSERVER_GOD=1 is set. Death-case tests send
     * `::god 0` after login. */
    {
        char const* exit_bmp = getenv("TORIRS_EXIT_BMP");
        char const* series = getenv("TORIRS_BMP_SERIES");
        char const* god = getenv("TORIRSSERVER_GOD");

        if( (exit_bmp && exit_bmp[0]) || (series && series[0]) ||
            (god && god[0] && atoi(god) != 0) )
            player->godmode = 1;
    }

    player->dest_x = -1;
    player->dest_z = -1;
    player->waypoint_index = -1;
    player->place_dirty = 1;
    player->masks |= TORIRSSERVER_PMASK_APPEARANCE;

    /* Full energy, run off. The sent-values are deliberately impossible so the
     * first flush is a send whatever the starting state is. */
    player->run_energy = TORIRSSERVER_RUN_ENERGY_MAX;
    player->run_toggle = 0;
    player->running = 0;
    player->run_energy_sent = -1;
    player->run_weight_sent = INT32_MIN;
    /* Display-panel layout: Resizable Classic. The save overlays this; login
     * must not reset it after load. */
    player->client_layout_mode = 1;
    /* No device report yet: not locked (TORIRS_CONTROL_DEVICE_REPORT). */
    player->device_score_x10 = -1;
    /* -1 is "no dropdown selection pending", and 0 is a real choice (Fixed),
     * so this cannot be left at the memset default. */
    player->settings_dropdown_choice = -1;

    for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
    {
        player->inv[i].obj_id = -1;
        player->inv[i].count = 0;
        for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
        {
            player->inv[i].var_key[v] = -1;
            player->inv[i].var_val[v] = 0;
        }
    }
    for( int i = 0; i < TORIRSSERVER_WORN_SLOTS; i++ )
    {
        player->worn[i].obj_id = -1;
        player->worn[i].count = 0;
        for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
        {
            player->worn[i].var_key[v] = -1;
            player->worn[i].var_val[v] = 0;
        }
    }

    /*
     * The two containers that live inside the player struct join the registry
     * here, over the storage they already have and the dirty masks the
     * appearance path and two selftests already read. Everything else content
     * names is created on first use by ToriRSServer_ContainerResolve — no inv id
     * enters C, which is why the collection container needed no line here.
     *
     * The worn set is the one container a write to which changes how its owner
     * looks; the registry raises TORIRSSERVER_PMASK_APPEARANCE for it, so the two
     * places that used to remember that by hand no longer can forget.
     */
    ToriRSServer_ContainerAdopt(player, ToriRSServer_Ids()->inv_backpack, player->inv, TORIRSSERVER_INV_SLOTS,
                            &player->inv_dirty, NULL, 0);
    ToriRSServer_ContainerAdopt(player, ToriRSServer_Ids()->inv_worn, player->worn, TORIRSSERVER_WORN_SLOTS,
                            &player->worn_dirty, NULL, 1);

    /* The containers exist empty, and a new character keeps them that way:
     * `[proc,newplayer_setup]` (player/newplayer.rs2) deals no kit. */
    ToriRSServer_BankInitPlayer(player);
    /* This client has no names for anybody yet. Explicit rather than relying on
     * the memset above, because 0 is a valid client slot and -1 is "free". */
    ToriRSServer_SlotMapReset(player);
    /* And no arrow, and no record of having sent one. Same reason: a stale
     * `sent_type` would suppress the first real HINT_ARROW of the session. */
    ToriRSServer_HintArrowReset(player);
}

/* ------------------------------------------------------------------ */
/* The world roster, and the window on to it                           */
/* ------------------------------------------------------------------ */

/*
 * Which roster entries are currently standing up.
 *
 * One byte per spawn, allocated on first use and sized to the content tree's
 * roster, which does not change while a process lives. File-static rather than
 * a field on the server for the same reason `ToriRSServer_ContentNpcSpawns` is:
 * the roster belongs to the content, and the selftest runs many *worlds*
 * against one content load. `world_static_npcs_reset` is what a new world
 * calls, and it clears the marks without reallocating.
 */
static uint8_t* g_static_realised;
static int g_static_realised_count;

static void
world_static_npcs_reset(void)
{
    int count = 0;

    ToriRSServer_ContentNpcSpawns(&count);
    if( count != g_static_realised_count )
    {
        ToriMem_Free(ToriMem_ServerWorld(), g_static_realised);
        g_static_realised =
            count > 0 ? ToriMem_Calloc(ToriMem_ServerWorld(), (size_t)count, 1) : NULL;
        g_static_realised_count = g_static_realised ? count : 0;
        return;
    }
    if( g_static_realised )
        memset(g_static_realised, 0, (size_t)g_static_realised_count);
}

void
ToriRSServer_WorldShutdown(struct ToriRSServer* srv)
{
    assert(srv);
    ToriRSServer_WorldReset(srv);
    ToriRSServer_SceneWindowsShutdown();
    ToriMem_Free(ToriMem_ServerWorld(), srv->death_handoffs);
    srv->death_handoffs = NULL;
    srv->death_handoff_count = 0;
    srv->death_handoff_capacity = 0;
    ToriMem_Free(ToriMem_ServerWorld(), g_static_realised);
    g_static_realised = NULL;
    g_static_realised_count = 0;
}

/*
 * World events. A name in `srv->world_events` is on; nothing else is. The
 * table is small and asked rarely (a roster sync, a script's `world_event`),
 * so a linear strcmp is the whole of it.
 */
int
ToriRSServer_WorldEventOn(
    const struct ToriRSServer* srv,
    const char* name)
{
    assert(srv);
    assert(name);
    for( int i = 0; i < srv->world_event_count; i++ )
    {
        if( strcmp(srv->world_events[i], name) == 0 )
            return 1;
    }
    return 0;
}

int
ToriRSServer_WorldEventSet(
    struct ToriRSServer* srv,
    const char* name,
    int on)
{
    size_t length;

    assert(srv);
    assert(name);
    length = strlen(name);
    assert(length > 0);
    assert(length < TORIRSSERVER_WORLD_EVENT_NAME);
    if( (ToriRSServer_WorldEventOn(srv, name) != 0) == (on != 0) )
        return 1;
    if( on )
    {
        if( srv->world_event_count >= TORIRSSERVER_WORLD_EVENT_MAX )
            return 0;
        memcpy(srv->world_events[srv->world_event_count], name, length + 1);
        srv->world_event_count++;
    }
    else
    {
        for( int i = 0; i < srv->world_event_count; i++ )
        {
            if( strcmp(srv->world_events[i], name) != 0 )
                continue;
            srv->world_event_count--;
            memmove(srv->world_events[i], srv->world_events[srv->world_event_count],
                    sizeof(srv->world_events[i]));
            break;
        }
    }
    fprintf(stderr, "torirsserver: world event %s %s\n", name, on ? "on" : "off");
    /* The event's tagged spawns stand up or go now, not at the next rebuild. */
    world_static_npcs_sync(srv);
    return 1;
}

void
ToriRSServer_WorldEventsFromEnv(struct ToriRSServer* srv)
{
    const char* env = getenv("TORIRSSERVER_EVENTS");

    assert(srv);
    srv->world_event_count = 0;
    while( env && *env )
    {
        char name[TORIRSSERVER_WORLD_EVENT_NAME];
        size_t length = strcspn(env, ", ");

        if( length > 0 && length < sizeof(name) )
        {
            memcpy(name, env, length);
            name[length] = '\0';
            if( !ToriRSServer_WorldEventOn(srv, name) &&
                srv->world_event_count < TORIRSSERVER_WORLD_EVENT_MAX )
            {
                memcpy(srv->world_events[srv->world_event_count], name, length + 1);
                srv->world_event_count++;
                fprintf(stderr, "torirsserver: world event %s on (TORIRSSERVER_EVENTS)\n", name);
            }
        }
        else if( length > 0 )
            fprintf(stderr, "torirsserver: TORIRSSERVER_EVENTS: `%.*s` is longer than %d\n",
                    (int)length, env, TORIRSSERVER_WORLD_EVENT_NAME - 1);
        env += length;
        while( *env == ',' || *env == ' ' )
            env++;
    }
}

/* A spawn tagged with a world event that is off: neither stood up nor kept. */
static int
static_spawn_event_off(
    const struct ToriRSServer* srv,
    const struct ToriRSServerMapNpcSpawn* spawn)
{
    const char* name;

    if( spawn->event < 0 )
        return 0;
    name = ToriRSServer_ContentEventName(spawn->event);
    assert(name);
    return !ToriRSServer_WorldEventOn(srv, name);
}

/* Chebyshev distance from a tile to the NEAREST of the sync's centres. */
static int
static_spawn_nearest_dist(
    const int* centre_x,
    const int* centre_z,
    int centre_count,
    int x,
    int z)
{
    int best = INT_MAX;

    assert(centre_x);
    assert(centre_z);
    assert(centre_count > 0);
    for( int i = 0; i < centre_count; i++ )
    {
        int dx = abs(x - centre_x[i]);
        int dz = abs(z - centre_z[i]);
        int dist = dx > dz ? dx : dz;

        if( dist < best )
            best = dist;
    }
    return best;
}

/*
 * Stand up the roster entries near the world's windows, retire the ones that
 * are near none of them.
 *
 * "Near" is against a set of centres now, not one: the root window's centre
 * (the boot anchor, always) plus the centre of every player's built window.
 * A spawn stands up within TORIRSSERVER_STATIC_SPAWN_IN of ANY centre and is
 * retired only beyond TORIRSSERVER_STATIC_SPAWN_OUT of ALL of them — the
 * hysteresis band is per centre, so a player walking a boundary still cannot
 * make a spawn flap, and a second player far away keeps their own
 * neighbourhood alive without disturbing anyone else's.
 *
 * Chebyshev distance from each centre tile, not Euclidean: the scene is a
 * square and so is everything else that reasons about it, and a circle
 * inscribed in it would retire npcs in the corners of the very window a
 * client is holding.
 *
 * Both halves are unconditional passes over their own domain rather than a diff
 * of the two, because the pool and the roster fall out of step for reasons that
 * are nobody's bug: an npc dies and its slot is reused, `npc_spawn` declines
 * because the pool is full, a script removes one. A pass that re-derives the
 * answer from `active` and `static_spawn` cannot drift; a pass that trusted a
 * remembered delta would leak a slot the first time one of those happened.
 */
static void
world_static_npcs_sync(struct ToriRSServer* srv)
{
    int count = 0;
    const struct ToriRSServerMapNpcSpawn* spawns = ToriRSServer_ContentNpcSpawns(&count);
    int centre_x[1 + TORIRSSERVER_PLAYER_MAX];
    int centre_z[1 + TORIRSSERVER_PLAYER_MAX];
    int centre_count = 0;
    int live = 0;
    int declined = 0;

    if( !srv->static_spawns_live || !spawns || count <= 0 )
        return;
    if( g_static_realised_count != count )
        world_static_npcs_reset();
    if( !g_static_realised )
        return;

    centre_x[centre_count] = ToriRSServer_SceneOrigin(srv->zone_x) + TORIRSSERVER_SCENE_TILES / 2;
    centre_z[centre_count] = ToriRSServer_SceneOrigin(srv->zone_z) + TORIRSSERVER_SCENE_TILES / 2;
    centre_count++;
    for( int i = 0; i < srv->player_count; i++ )
    {
        struct ToriRSServerPlayer* player = &srv->players[i];

        if( !player->active )
            continue;
        if( !ToriRSServer_SceneWindowBuilt(ToriRSServer_PlayerSceneWindow(player)) )
            continue;
        centre_x[centre_count] =
            ToriRSServer_SceneOrigin(player->zone_x) + TORIRSSERVER_SCENE_TILES / 2;
        centre_z[centre_count] =
            ToriRSServer_SceneOrigin(player->zone_z) + TORIRSSERVER_SCENE_TILES / 2;
        centre_count++;
    }

    /*
     * Retire first. This used to also make the freed slots available to the
     * incoming npcs below in the same pass — it no longer does, on purpose:
     * `ToriRSServer_WorldNpcFree` defers a slot's reuse eligibility until
     * `ToriRSServer_WorldNpcReap` runs at the end of the tick, after every
     * player's NPC_INFO has already gone out (docs/torirs_server_npc_slot_reap.md).
     * An incoming spawn below that would have landed on one of these exact
     * slots instead gets declined and picked up on the next rebuild pass —
     * a one-pass lag, not a capacity problem against a 4096-slot pool. Still
     * retiring first, rather than after the incoming loop: a player crossing
     * a boundary gains and loses roughly the same number, and doing it the
     * other way round would make the pool briefly need to hold both sides at
     * once regardless of the reap timing.
     */
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        int index = npc->static_spawn;
        int out_of_view;

        if( !npc->active || index < 0 || index >= count )
            continue;
        out_of_view = static_spawn_nearest_dist(centre_x, centre_z, centre_count,
                                                spawns[index].x, spawns[index].z) >
                      TORIRSSERVER_STATIC_SPAWN_OUT;
        if( !static_spawn_event_off(srv, &spawns[index]) && !out_of_view )
            continue;
        /* The ordinary NPC_INFO remove path, the same one a despawn uses: the
         * client is told the way it is told about everything else. Nothing here
         * is a death, so no drop is rolled and no `[ai_death]` runs — this npc
         * is not dying, the world is looking away from it.
         *
         * Or it was dying, and nobody is near enough to have watched: a
         * battlefield_gnomeknight killed by a khazard trooper (npc against
         * npc, Tree Gnome Village's battlefield) when the only player
         * teleported away mid-animation. That is no vanishing anyone saw, so
         * the SILENT DEATH meter is told so. Not for an event's spawn retired
         * where a player stands: that one can be in view. */
        npc->retired_out_of_view = out_of_view;
        npc_set_occupancy(npc, 0);
        ToriRSServer_WorldNpcFree(srv, slot);
        /*
         * And out of the ZoneMap, now rather than at the next sync.
         *
         * torirs_server_zone.h says the pool allocators must refile before they
         * recycle a slot, and this is one — orthogonal to `pending_free`,
         * which only gates *pool* reuse: the ZoneMap's own membership is a
         * separate concern, and waiting for phase 8 to reconcile it was
         * invisible while a client's area was rebuilt from the map every
         * tick, and is not now — the area is pushed to, so an entity that
         * leaves the map without saying so stays in whichever areas had
         * already taken it.
         */
        ToriRSServer_ZoneNpcRefile(srv, slot);
        g_static_realised[index] = 0;
    }

    for( int i = 0; i < count; i++ )
    {
        int slot;

        if( g_static_realised[i] )
        {
            live++;
            continue;
        }
        if( static_spawn_nearest_dist(centre_x, centre_z, centre_count, spawns[i].x,
                                      spawns[i].z) > TORIRSSERVER_STATIC_SPAWN_IN )
            continue;
        if( static_spawn_event_off(srv, &spawns[i]) )
            continue;
        slot = npc_spawn(srv, spawns[i].npc_id, spawns[i].x, spawns[i].z, spawns[i].level);
        if( slot < 0 )
        {
            declined++;
            continue;
        }
        srv->npcs[slot].static_spawn = i;
        g_static_realised[i] = 1;
        live++;
    }

    srv->static_npcs_live = live;
    /* `npc_spawn` already names each refusal; this says how big the shortfall
     * was, which is the number that decides whether TORIRSSERVER_NPC_MAX is wrong.
     * Silence here would read as a scene bug — an empty patch of world — rather
     * than as the pool running out. */
    if( declined )
        fprintf(stderr,
                "torirsserver: %d roster spawn(s) declined across %d window centre(s) — the "
                "npc pool (%d) is smaller than these windows need\n",
                declined, centre_count, TORIRSSERVER_NPC_MAX);
}

/*
 * The npcs and ground objs the map squares state. Part of the world, not of a
 * login — which is why it moved out of what is now ToriRSServer_WorldPlayerInit.
 */
static void
ToriRSServer_WorldBuildEntities(struct ToriRSServer* srv)
{
    /*
     * The npc roster comes from the content tree's `.spawn` files — 23,139 of
     * them, every static npc in OldSchool, sourced and checked against this
     * cache by tools/gen_spawns.py (docs/ITEM_AND_NPCS.md).
     *
     * This used to create all of them, and the comment that stood here defended
     * it: the client is told about npcs within 15 tiles, but the player can
     * walk, and an npc that does not exist until you approach it would pop into
     * being with full hitpoints in front of you.
     *
     * The defence is right and the implementation could not survive the real
     * roster — 23,139 npcs cannot exist at once on a wire whose npc slot is 14
     * bits. `world_static_npcs_sync` keeps the property and drops the loop: a
     * spawn stands up 160 tiles out and is retired at 224, so it has existed
     * for a hundred tiles' walking before anyone can see it. See
     * TORIRSSERVER_STATIC_SPAWN_IN.
     */
    memset(srv->npcs, 0, sizeof(srv->npcs));
    /* memset leaves death/respawn/despawn at 0. Respawn treats `respawn_tick < 0`
     * as "not scheduled", so a zeroed slot would be revived on tick 0 as a
     * ghost and fill the whole pool before content ever npc_adds. */
    for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
    {
        srv->npcs[i].death_tick = -1;
        srv->npcs[i].respawn_tick = -1;
        srv->npcs[i].despawn_tick = -1;
        srv->npcs[i].anim_id = -1;
        srv->npcs[i].defend_proj_tick = -1;
    }
    {
        int count = 0;

        ToriRSServer_ContentNpcSpawns(&count);
        world_static_npcs_reset();
        srv->static_spawns_live = 1;
        world_static_npcs_sync(srv);

        if( count == 0 )
        {
            /* No content tree. One npc beside the home tile keeps every
             * npc-facing path — talking, fighting, NPC_INFO itself — reachable
             * rather than dead, the same way the script fallbacks do. */
            npc_spawn(srv, 3105, g_home_x + 2, g_home_z + 1, 0);
        }
        fprintf(stderr, "torirsserver: npc roster %d spawn(s), %d standing, slot_max=%d\n",
                count, srv->static_npcs_live, srv->npc_slot_max);
        /*
         * Config ids the wire cannot state in an add record.
         *
         * NPC_INFO's add carries TORIRSSERVER_NPC_TYPE_BITS of type — 14, which is
         * the deob's `gBits(14)`. A larger config id is legal and reaches the
         * client through CHANGE_TYPE in the same packet
         * (`npc_initial_wire_type`), so this is a note rather than an error;
         * what it protects against is that shim quietly being removed while
         * content still allocates above the field.
         *
         * Not to be confused with the npc's *index*, which is 16 bits and is
         * this client's own name for it (struct ToriRSServerPlayerSlotMap) — that
         * one no longer has anything to do with how big the world pool is.
         */
        {
            int wide = 0;

            for( int slot = 0; slot < srv->npc_slot_max; slot++ )
                if( srv->npcs[slot].active && srv->npcs[slot].type > TORIRSSERVER_NPC_TYPE_MAX )
                    wide++;
            if( wide )
                fprintf(stderr,
                        "torirsserver: %d npc(s) carry a config id above %d — reaching the client "
                        "through CHANGE_TYPE, not the add record\n",
                        wide, TORIRSSERVER_NPC_TYPE_MAX);
        }
    }

    /* Ground objs, from the same map squares. Duration -1 marks them spawns,
     * which come back after they are taken. */
    memset(srv->ground, 0, sizeof(srv->ground));
    /* As the npc pool above: memset leaves the timers at 0, and ground_tick
     * reads `respawn_tick >= 0` on an inactive slot as a taken spawn due
     * back -- so every unused slot came back on tick 0 as an obj 0 at 0,0,
     * the pool was full, and the next drop anywhere took the slot of a
     * spawn waiting to return (One Small Favour's pigeon cages never did). */
    for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
    {
        srv->ground[i].respawn_tick = -1;
        srv->ground[i].despawn_tick = -1;
        srv->ground[i].public_tick = -1;
    }
    {
        int count = 0;
        const struct ToriRSServerMapObjSpawn* spawns = ToriRSServer_ContentObjSpawns(&count);

        for( int i = 0; i < count; i++ )
            ToriRSServer_WorldObjAdd(srv, spawns[i].obj_id, spawns[i].count, spawns[i].x,
                                  spawns[i].z, spawns[i].level, -1);
    }
}

void
ToriRSServer_WorldLogin(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;

    /* Everything below is this player's, and several of the calls still reach
     * the world for it. */
    ToriRSServer_WorldSetActive(srv, player);

    /*
     * -1. The save, before anything reads or sends the player's state.
     *
     * `ToriRSServer_SavePlayer`/`ToriRSServer_LoadPlayer` were written complete and
     * then had **no callers at all** — persistence has been dead code since it
     * landed, which is why `player/newplayer.rs2`'s `%newplayer_seeded` gate
     * reads as a declaration of intent rather than a behaviour. These two calls
     * (and the one in ToriRSServer_WorldRemovePlayer) are the whole of it.
     *
     * Position matters twice over. Before step 1, because everything below
     * *sends* what the load just changed — the scene is placed from `x`/`z`,
     * UPDATE_STAT and UPDATE_INV_FULL go out of steps 4 and 5, and a load after
     * them would leave the client showing a fresh character. And before
     * `[login,_]` (which phase 7 runs on the next tick), because that is what
     * makes the seed gate work at all: `~newplayer_setup` tests
     * `%newplayer_seeded`, and a returning player has to be carrying it by
     * then or the opening kit is dealt again on top of whatever they had.
     *
     * A missing file is a new character, not an error — `ToriRSServer_LoadPlayer`
     * says so by returning 0 on ENOENT — so there is nothing to handle here.
     */
    /* The occupancy follows the player to where the save puts them.
     * ToriRSServer_WorldPlayerInit stamped the home tile, and the load moves
     * x/z without a step: before this the stamp stayed on the home tile for
     * the life of the world -- a PLAYER_OCC nobody stood on, blocking every
     * npc that wandered onto Lumbridge's courtyard (relay f2, 2026-10-12: a
     * man stood blocked at 3222,3217 on scriptrun, and the two lanes' logs
     * parted on it). Restamped below, once the boat has placed them too. */
    player_set_occupancy(player, 0);
    /* Before the save, which overwrites whatever it states. */
    ToriRSServer_WorldVarpDefaults(player);
    if( player->session && player->session->save_prefetched )
    {
        /* Read by the host's pool, after any save of this account it was
         * still writing (torirs_server_pool.h's key order): no disk here. */
        struct ToriRSServerSession* session = player->session;
        int loaded = session->save_len > 0 &&
                     ToriRSServer_LoadPlayerFrom(player, session->save_bytes, session->save_len,
                                                 ToriRSServer_SavePath(player->account_name));

        ToriMem_Free(ToriMem_ServerPlayers(), session->save_bytes);
        session->save_bytes = NULL;
        session->save_len = 0;
        session->save_prefetched = 0;
        if( !loaded )
            ToriRSServer_WorldPlaceNewCharacter(player);
    }
    else if( !ToriRSServer_LoadPlayer(player, ToriRSServer_SavePath(player->account_name)) )
        ToriRSServer_WorldPlaceNewCharacter(player);
    /* The save may carry a display name set on Tutorial Island; the friend
     * service is told this player's name below, by this key. */
    player->name37 = (int64_t)strtobase37(player->display_name);
    /* Reconstruct an at-sea owned boat before the login scene/GPI coordinate
     * is emitted. The save holds a safe root fallback and relative deck tile,
     * so a process restart never treats a recycled pool square as a location. */
    ToriRSServer_VesselLogin(srv, player);
    player_set_occupancy(player, 1);
    /* The save restores boosted HP into the stat array; the DAMAGE mask and
     * death check read player->hitpoints. LostCity's PlayerLoading writes both
     * together (`levels[i] = sav.g1()`); hydrate here so a returning character
     * is not already dead before the first hit. */
    player->hitpoints = player->stat_boosted[TORIRSSERVER_STAT_HITPOINTS];
    ToriRSServer_CombatSyncHitpoints(player);

    /*
     * The save decides where this player stands, and this player's own scene
     * window has never been built.  Centre and build it before the login
     * REBUILD/GPI init is encoded.  If this is deferred to phase_info on the
     * first tick, the client receives a perfectly valid GPI coordinate that is
     * outside its current WorldView: the tracker is high-resolution but no
     * local Player entity can be materialized.  RuneLite then enters
     * LOGGED_IN and delivers StatChanged/GameTick callbacks with
     * getLocalPlayer() == null until the corrective rebuild arrives.
     *
     * maybe_rebuild builds only the windows whose owners need one — for a
     * fresh login that is exactly this player, whose window is unbuilt. The
     * explicit login rebuild below fulfils the debt it marks; other players'
     * windows are untouched, so nobody else owes anything.
     */
    if( srv->verbose )
        fprintf(stderr,
                "torirsserver: login scene preflight player=%d,%d level=%d "
                "window_zone=%d,%d built=%d players=%d active=%d\n",
                player->x, player->z, player->level, player->zone_x, player->zone_z,
                ToriRSServer_SceneWindowBuilt(ToriRSServer_PlayerSceneWindow(player)),
                srv->player_count, player->active);
    maybe_rebuild(srv);
    if( srv->verbose )
        fprintf(stderr,
                "torirsserver: login scene ready zone=%d,%d origin=%d,%d pending=%d\n",
                player->zone_x, player->zone_z, ToriRSServer_SceneOrigin(player->zone_x),
                ToriRSServer_SceneOrigin(player->zone_z), player->rebuild_pending);

    /*
     * 0. Presence, before any packet.
     *
     * The reference's `player_login` message to the friend server
     * (FriendServer.ts:107-142), minus the parts a one-process, one-world
     * server has no use for. What it does NOT do here is the other half of that
     * handler — the friend-list dump and the follower broadcast — because those
     * are packets and this module owns no encoder; they belong with the wire.
     * Registering here regardless is what makes the roster true even while the
     * wire is unwritten: `alice adds bob` has to work whether or not anything
     * is told about it.
     *
     * Chat modes come off the save. `ToriRSServer_LoadPlayer` above has already
     * filled `saved_chat_*_mode`, and these three reads are the only ones: the
     * service is the live copy from here on (torirs_server_friends.h), and
     * CHAT_SETMODE writes it there.
     *
     * A character with no [chat] section -- a new one, or a save written before
     * the key existed -- carries the reference's own defaults (Player.ts:307-309:
     * public, private and trade all ON, which is 0 in each of the three
     * encodings), so the previous unconditional constants are what an old save
     * still gets. Resetting Private Chat to ON on every login was the bug: a
     * player who set it to Friends or Off found it on again next session, and
     * Board-friend reads exactly that mode.
     */
    /* And how the name is spelled, which every friend and ignore row that
     * names this player carries (the save's `display_name`). A name the
     * roster refuses (one base 37 cannot hold) has no row to spell. */
    if( ToriRSServer_FriendsLogin(player->name37, player->saved_chat_public_mode,
                                  player->saved_chat_private_mode,
                                  player->saved_chat_trade_mode, player->staff_level) )
        ToriRSServer_FriendsSetDisplayName(player->name37, player->display_name);

    /*
     * 1. The scene.
     *
     * Revision 230 applies its rebuild synchronously and retains the legacy
     * one-piece login burst. Revision 239 swaps WorldViews asynchronously and
     * explicitly reports completion with MAP_BUILD_COMPLETE; packets sent now
     * are not evidence that the new scene consumed them. Hold every dependent
     * packet until that acknowledgement reaches handle_map_build_complete.
     */
    /*
     * 0b. The deferred reconnect response, between the save and the rebuild.
     *
     * torirs_server_session.c holds RECONNECT_OK back precisely to reach this point:
     * the response carries the player-info init block, and the block states
     * where the player is, which the save above has only just decided. It also
     * has to precede every game packet — a login response read out of the game
     * stream is 3+ bytes of desync, not a late message — and the rebuild on
     * the next line is the first of them.
     */
    player->login_reconnect = player->session && player->session->reconnect;
    if( player->session && player->session->reconnect )
    {
        ToriRSServer_SendReconnectOk(player);
        player->session->reconnect = 0;
    }
    /*
     * 0c. The deferred LoginResponse.Ok, for the same reason one line up and a
     * different missing fact.
     *
     * RECONNECT_OK waited on the save; this waits on the pool slot. The
     * response states the index the client will treat as itself, and the
     * handshake that would have written it runs BEFORE any host has handed
     * this session a player — so it used to state slot 1 for everyone, which
     * is the first player's index. One client never noticed. Two did: the
     * second was told it was the first, so its GPI table was skewed by one
     * slot and its camera locked onto the other player.
     *
     * A no-op for a reconnect and for every pre-239 wire; see
     * ToriRSServer_SessionSendLoginOk.
     */
    if( player->session )
        ToriRSServer_SessionSendLoginOk(player->session);

    player->login_pending = 0;
    player->login_scene_pending = srv->wire && srv->wire->revision >= 239;
    /*
     * A fresh login INTO an instance (a raid room that lingered while its
     * player was away) still needs the login rebuild's GPI init: only the
     * REBUILD_NORMAL login variant carries it, and REBUILD_REGION, which
     * ToriRSServer_SendRebuild sends in an instance, never does. Without it
     * the client never tracks itself -- PLAYER_INFO reads as noise, its own
     * actor is missing (no splats on it, a void tile) -- which is what a
     * re-login inside the Archive got (2026-10-22, drive.relog). So the login
     * variant goes first, at the player's own zone, seeding the table, and
     * the region rebuild follows and draws the instanced scene. A reconnect
     * (RECONNECT_OK already sent the init) and a login on the normal map are
     * untouched: the first is tracked already, the second is this packet.
     */
    if( !ToriRSServer_PidSetHas(&player->player_tracked, player->pid) )
    {
        int anchor_x = player->x;
        int anchor_z = player->z;

        ToriRSServer_PlayerSceneAnchor(srv, player, &anchor_x, &anchor_z);
        if( ToriRSServer_MapInstanceFind(anchor_x, anchor_z) != 0 )
            ToriRSServer_SendRebuildNormal(player);
    }
    ToriRSServer_SendRebuild(player);
    player->rebuild_pending = 0;
    if( player->login_scene_pending )
    {
        if( srv->verbose )
            fprintf(stderr,
                    "torirsserver: login scene barrier armed; waiting for MAP_BUILD_COMPLETE\n");
        return;
    }

    ToriRSServer_WorldLoginFinish(player);
}

/*
 * Does this login open on the welcome screen?
 *
 * Every Jagex login does, desktop and phone (RSProx index 4339 [0], 4396,
 * 4367, 4398 [0]); Play is what switches to the layout -- once the player has
 * left Tutorial Island. A login still on the island opens its layout directly
 * (index 4289: `tutorial` 1, IF_OPENTOP toplevel_pre_eoc, no welcome screen;
 * index 4288: `tutorial` 1000, the welcome screen). A reconnect does not either:
 * it resumes a session that was already past it. And neither does anything
 * that is not a person at a client: a sessionless scriptrun bot or selftest
 * player, a content test driving a client (TORIRS_CONTENT_TEST), or a run that
 * asks (TORIRSSERVER_SKIP_WELCOME) -- those would only wait on a click nobody
 * makes, and their tick logs stay what they were -- unless that account typed
 * `::welcome` (srv->welcome_next_login): a test of the screen itself.
 */
static int
login_shows_welcome(struct ToriRSServerPlayer const* player)
{
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();
    int varp_tutorial;
    int tutorial_complete;

    if( !player->session || player->login_reconnect )
        return 0;
    /* A world with no welcome screen (OS1's states it absent) asks nothing of
     * the tutorial's progress either. */
    if( ids->iface_toplevel_display <= 0 || ids->iface_welcome_screen <= 0 ||
        ids->com_toplevel_display_displaymodal <= 0 )
        return 0;
    if( (getenv("TORIRS_CONTENT_TEST") || getenv("TORIRSSERVER_SKIP_WELCOME")) &&
        (!player->world->welcome_next_login[0] ||
         strcmp(player->world->welcome_next_login, player->account_name) != 0) )
        return 0;
    varp_tutorial = ToriRSServer_WorldVarp("varp_tutorial");
    tutorial_complete = ToriRSServer_ContentConstantInt("tutorial_complete", -1);
    if( varp_tutorial < 0 || tutorial_complete < 0 ||
        ToriRSServer_Varp(player, varp_tutorial) < tutorial_complete )
        return 0;
    return 1;
}

/*
 * The welcome screen, as the login burst sends it (identical in indexes 4339,
 * 4396 and 4367): the message of the week -- its text and its two models --,
 * welcome_screen modal in displaymodal, the update-broadcast link and the CRM
 * banner with its Play button. Jagex sends the text and the two model scripts
 * just before IF_OPENTOP; here they follow the mount, so the components they
 * address exist when they arrive.
 *
 * welcome_screen:motw is an empty text component in the cache, and no client
 * script writes it: without this IF_SETTEXT the bottom scroll is bare
 * parchment. The text belongs with the models -- the same week's message
 * (The Fractured Archive, its guardian in model1); a later week changes all
 * three together (index 4447: Halloween, models 38921 and 2388).
 */
static const char k_welcome_motw_text[] =
    "<col=006000>The Fractured Archive</col> is finally here. Find the entrance near the "
    "<col=004000>Guthixian Temple</col> if you think you're strong enough to take on "
    "<col=731d1d>Old School's fourth raid.</col>";

void
ToriRSServer_WorldOpenWelcomeScreen(struct ToriRSServerPlayer* player)
{
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();
    int model1[9] = { ids->com_welcome_screen_model1, 62570, 0, 80, 2023, 1954, 0, 2000, 14746 };
    int model2[9] = { ids->com_welcome_screen_model2, 62123, 0, 0, 294, 393, 0, 500, -1 };
    const char* broadcast_strv[2] = { "https://osrs.game/UpdateBroadcast", "Learn More" };
    int const banner_intv[6] = { 781, 1, 1104, 0, -1, -1 };
    const char* banner_strv[6] = { NULL, NULL, NULL, "Play", NULL, NULL };

    assert(player);
    assert(ids->com_welcome_screen_motw > 0);
    ToriRSServer_SendIfOpensub(player,
                               TORIRSSERVER_COM_GROUP(ids->com_toplevel_display_displaymodal),
                               TORIRSSERVER_COM_CHILD(ids->com_toplevel_display_displaymodal),
                               ids->iface_welcome_screen,
                               0);
    ToriRSServer_SendIfSettext(player, ids->com_welcome_screen_motw, k_welcome_motw_text);
    ToriRSServer_SendRunClientscript(player, 233, model1, 9);
    ToriRSServer_SendRunClientscript(player, 233, model2, 9);
    ToriRSServer_SendRunClientscriptMixed(player, 1080, "ss", NULL, broadcast_strv, 2);
    ToriRSServer_SendRunClientscriptMixed(player, 1189, "iiisii", banner_intv, banner_strv, 6);
}

/* Everything that requires the rebuilt scene and its embedded GPI init. */
static void
ToriRSServer_WorldLoginFinish(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();

    ToriRSServer_WorldSetActive(srv, player);
    if( srv->hiscores_log )
        ToriRSServer_HiscoresLogLogin(srv->hiscores_log, player, (long long)time(NULL));

    /* Root-world info batches start by selecting their world and plane. The
     * login rebuild's GPI block only seeds the player-coordinate tracker. */
    ToriRSServer_SendSetActiveWorld(player);

    /*
     * 1a. The world menu's ops, shown. The client never resets its hide-ops
     * itself (deob: Statics.field2218 / field4203 / field3892 are written only
     * by HIDENPCOPS / HIDEOBJOPS / HIDELOCOPS), so the login states them, first
     * thing on tick 0 -- every login in the 60 newest RSProx sessions, e.g.
     * index 4696 [0]. Without it a client that last saw a cutscene's lock kept
     * Examine-only npcs and locs (no bank) through a logout and a new login
     * (live 2026-12-02, after a canoe ride cut by a lost link).
     */
    ToriRSServer_SendHideOps(player, PKT_NAME_HIDENPCOPS, 0);
    ToriRSServer_SendHideOps(player, PKT_NAME_HIDELOCOPS, 0);
    ToriRSServer_SendHideOps(player, PKT_NAME_HIDEOBJOPS, 0);

    /*
     * The welcome line and a "Did you know?" tip, next on tick 0, before the
     * local actor (index 4696 [0]; "Welcome to Old School RuneScape." as type
     * 108 in 1,211 of 1,215 cached transcripts, a type-117 tip after it in 264
     * of the newest 300). The tips are content: player/configs/login_tips.enum,
     * every distinct one recorded, one picked at random.
     */
    ToriRSServer_SendMessageTyped(player, 108, "Welcome to Old School RuneScape.");
    {
        const struct ToriRSServerEnumDef* tips = ToriRSServer_ContentEnum("login_tips");

        if( tips && tips->output_is_string && tips->count > 0 )
        {
            const struct ToriRSServerEnumValue* tip =
                &tips->values[ToriRSServer_Random(srv, 0, tips->count - 1)];

            if( tip->text )
                ToriRSServer_SendMessageTyped(player, 117, tip->text);
        }
    }

    /*
     * 1b. Establish the local actor before any plugin-visible client state.
     *
     * UPDATE_STAT posts RuneLite StatChanged events synchronously while the
     * packet is decoded.  When the first PLAYER_INFO used to live at the end of
     * the login burst, getLocalPlayer() was still null during all 23 events;
     * the stock Agility plugin consequently threw on login.  A painted scene
     * hid the ordering bug because the actor appeared a few packets later.
     *
     * Classic revisions need UPDATE_PID first. Revision 239+ (and osrs1)
     * receive the same index in the login response (the wire's local_pid is
     * WIRE_PID_LOGIN_REPLY, and ToriRSServer_SendUpdatePid sends nothing), then the rebuild's embedded GPI init seeds that index. In both
     * cases the following PLAYER_INFO is the transition that materializes the
     * actor in the freshly rebuilt world view.
     */
    ToriRSServer_SendUpdatePid(player, player->pid);
    /* One PLAYER_INFO carries the whole of the login, as Jagex's does
     * (RSProx index 4378 [0]: move_speed and appearance in the login tick,
     * none on the next): the move speed is settled here rather than by the
     * tick, and what this send delivered is not sent again. No other client
     * sees this player yet -- each is sent it on entering view. */
    player_move_speed_sync(player);
    player->masks |= TORIRSSERVER_PMASK_APPEARANCE;
    ToriRSServer_SendPlayerInfo(player);
    player->masks &= ~(uint32_t)(TORIRSSERVER_PMASK_APPEARANCE | TORIRSSERVER_PMASK_MOVE_SPEED);

    /* Prime client-visible wall-clock state before mounting the gameframe.
     * magic_spellbook's onload compares date_minutes (varp 3078) with the Home
     * and Minigame Teleport last-use stamps (892/888). A fresh client has zero
     * for all three, so mounting first makes 0-0 look like both teleports were
     * just used and dims them. The proc owns the var meanings and the minute
     * timer; this ordering is the engine's responsibility. */
    ToriRSServer_ScriptsRunProc(srv, "[proc,teleport_cooldowns_login]", NULL, 0);

    /* 2. Gameframe root + the HUD and sidebar panels mounted into it.
     *    Mount table is content `gameframe.enum`. Open the top that matches the
     *    saved Display-panel preference immediately (Fixed / Classic / Modern);
     *    ~gameframe_login_mode then syncs the client canvas without queuing a
     *    second IF_OPENTOP.  A second open on the following tick rebuilds every
     *    widget and discards all IF_SETEVENTS sent by the login procs.  Actual
     *    WINDOW_STATUS mode changes still use ~gameframe_set_mode and remount.
     *    Mode defaults to 1 in player init; the save overlays it. Do not reset
     *    it here.
     *
     *    A world that states `feature:gameframe = -` mounts its own frame from
     *    its [login] script (OS1's one fixed frame and the tabs its tutorial
     *    has given so far), so the engine opens nothing here. */
    if( !ToriRSServer_IdsFeatureAbsent("gameframe") )
    {
        int mode = player->client_layout_mode;
        int iface = ids->iface_gameframe;
        int32_t args[1];
        int const mobile = ToriRSServer_PlayerIsMobile(player) && ids->iface_toplevel_osm > 0;
        int const varp_client_mobile = ToriRSServer_WorldVarp("varp_torirs_client_mobile");

        if( mode < 0 || mode > 2 )
            mode = 1;
        player->client_layout_mode = mode;
        if( mode == 0 )
            iface = ids->iface_toplevel;
        else if( mode == 2 )
            iface = ids->iface_toplevel_pre_eoc;
        /* A mobile client gets the mobile gameframe whatever its saved
         * desktop mode says: the cache scripts lay out for `toplevel_osm`
         * when ~script1972 answers mobile (clienttype 7 / on_mobile), and a
         * desktop top under those scripts puts every side panel and tab
         * where the mobile frame would have it. The mode stays the saved
         * desktop preference, and %client_mobile tells ~gameframe_apply_mode
         * to keep this top across WINDOW_STATUS changes. */
        if( mobile )
            iface = ids->iface_toplevel_osm;
        if( varp_client_mobile >= 0 )
            ToriRSServer_WorldSetVarpOn(srv, player, varp_client_mobile, mobile ? 1 : 0);
        /* A person's client starts on the welcome screen's root; its Play
         * (`[if_button1,welcome_screen:play]`, player/scripts/welcome_screen.rs2)
         * switches to `iface`, by the same rule from the same varps. */
        if( login_shows_welcome(player) )
        {
            /* A `::welcome` asked for this one login; it is spent. */
            srv->welcome_next_login[0] = '\0';
            ToriRSServer_GameframeOpentop(player, ids->iface_toplevel_display);
            ToriRSServer_SendIfOpensub(player,
                                       TORIRSSERVER_COM_GROUP(ids->com_toplevel_display_orbs),
                                       TORIRSSERVER_COM_CHILD(ids->com_toplevel_display_orbs),
                                       mobile ? ids->iface_orbs_osm : ids->iface_orbs,
                                       1);
            ToriRSServer_ScriptsEngineMounted(player, mobile ? ids->iface_orbs_osm : ids->iface_orbs);
            ToriRSServer_WorldOpenWelcomeScreen(player);
        }
        else
            ToriRSServer_GameframeOpentop(player, iface);
        args[0] = mode;
        ToriRSServer_ScriptsRunProc(srv, "[proc,gameframe_login_mode]", args, 1);
    }

    /* Revision 239 moved the stock camera limits out of cache-script literals
     * and into four server-initialised varcs. Clientscript 605 writes exactly
     * (small min, small max, large min, large max); camera_do_zoom clamps both
     * wheel and slider paths against them. Leaving them at Java's zero default
     * collapses every input to a single FOV and makes all three controls look
     * dead even though AWT and the CS2 callbacks ran. These are the stock
     * limits used by the revision-239 scripts: 128 outer, 896 inner, for both
     * viewport endpoints. */
    if( srv->wire && srv->wire->revision >= 239 )
    {
        static const int zoom_limits[4] = { 128, 896, 128, 896 };
        ToriRSServer_SendRunClientscript(player, 605, zoom_limits, 4);
    }

    /*
     * Arm the client-side helpers the Activities settings are made of.
     *
     * Clientscript 4743 is the cache's own initialiser for that whole layer:
     * it installs the CLIENTOP_* rows ("Mark tile", "Tag") and sets up every
     * HIGHLIGHT_* group from its varbit -- the tile indicators, Agility
     * obstacles, fishing spots, poll booths, the clue scroll helper. Nothing
     * inside the cache calls it. Its two entry points are clientscript 876,
     * which the reference server runs at login, and 5487, which takes no
     * arguments and reaches it through 5488.
     *
     * 5487 is sent rather than 876 because 5488's body is a strict SUBSET of
     * 876's -- 4743, 5325, 4560, all three of which 876 also calls -- while
     * 876 additionally wants the login message's four arguments (a welcome
     * line and a last-login stamp) that this server does not have. Sending
     * 876 with invented arguments would arm the same layer and print a wrong
     * welcome message beside it.
     *
     * Without this the whole Activities category is inert in a way that looks
     * exactly like the client ignoring it: the panel's toggles write their
     * varbits, and the scripts that read them never run. See
     * NXT_CLIENT_PLUGINS.md.
     */
    if( srv->wire && srv->wire->revision >= 239 )
        ToriRSServer_SendRunClientscript(player, 5487, NULL, 0);

    /*
     * 3. What the item containers permit is content's.
     *
     * `~containers_login` and `~worn_tab_login` (player/containers.rs2) arm the
     * drag bits and the worn tab's Remove. This was two `if_setevents` calls
     * here with the mask spelled as `1 << 17 | 1 << 20`, and eleven more in
     * torirs_server_equipment.c — UI permissions, decided in C, which is the one kind
     * of decision the rev-230 protocol moved to the server precisely so it
     * could be a policy rather than a cache flag.
     *
     * There is no reference for it: the 2004 protocol has no IF_SETEVENTS, so
     * LostCity has nothing to port. The shape follows its `[login]` procs.
     */
    /*    …and on the world map orb, whose verbs are the server's alone. */
    ToriRSServer_WorldMapLogin(srv);

    /* 4. Player state. The pid and first PLAYER_INFO were deliberately sent in
     *    step 1b, before anything here can post a RuneLite event. */
    /* Both orb numbers, unconditionally: the per-tick flush only sends what
     * changed, and a session that starts full would otherwise never send one. */
    player->run_energy_sent = player->run_energy;
    ToriRSServer_SendRunEnergy(player, player->run_energy_sent);

    /* The combat tab's varps are NOT sent here. They are ordinary varp writes
     * in [login,_] (content/scripts/player/login.rs2), declared transmit=yes in
     * player_controls.varp, and phase 10 puts them on the wire like any other
     * changed varp. A server operator changing the opening attack style should
     * not need a compiler. */
    player->run_weight_sent = player_weight_grams(player) / 1000;
    ToriRSServer_SendRunWeight(player, player->run_weight_sent);
    for( int stat = 0; stat < TORIRSSERVER_STAT_COUNT; stat++ )
        ToriRSServer_SendStat(
            player,
            stat,
            player->stat_level[stat],
            player->stat_xp_tenths[stat] / 10,
            player->stat_boosted[stat]);
    /* The minimap shown, right after the stats as Jagex sends it (index 4696
     * [0], every recent login); the restated half of the same lock as 1a. */
    ToriRSServer_SendMinimapToggle(player, 0);

    /*
     * 4b. The varps a save brought back, in full.
     *
     * The other half of persistence, and the half that is easy to miss: the
     * loader writes `player->varps[]` directly, so nothing marks them changed
     * and phase 10 — which sends only what moved *this tick* — has nothing to
     * send. The state was restored perfectly and the client was never told, so
     * a returning player's Tool Leprechaun store read 0/100 over five rakes
     * that really were in it.
     *
     * Non-zero is the right filter, not "was in the file": the client starts
     * every session with a zeroed varp table, so a zero is already agreed and
     * anything else has to be stated. For a new character that sends nothing at
     * all, which is exactly what it did before.
     *
     * Sent directly rather than through `ToriRSServer_WorldMarkVarp`, for the same
     * reason the containers above are: the dirty list is 64 entries wide and
     * describes one tick's changes, and a character with a hundred perm varps
     * is not a change.
     */
    world_send_varps_full(player);

    /*
     * 5. Containers, in full. Deltas take over from the next tick.
     *
     * A bind, not a bare send: binding is what puts the container on the
     * registry's flush list, and it sends the full update on the way (the
     * reference's `invListenOnCom`, which transmits when a listener is added).
     * The engine binds these two because nothing else does — no content script
     * runs `inv_transmit` for the sidebar's own panels — and the ids are still
     * content's, resolved names rather than literals.
     */
    /* "Does this world have a backpack?" is answered here, once: a world whose
     * register names no `inv` (or no `worn`) -- a revision the engine's id
     * register was not written against, before its lane says which inv it
     * means -- mounts no panel for it rather than binding inv -1. */
    if( ids->inv_backpack >= 0 && ids->com_inventory_items >= 0 )
        ToriRSServer_ContainerBind(srv, player, ids->inv_backpack, ids->com_inventory_items);
    if( ids->inv_worn >= 0 && ids->com_wornitems_items >= 0 )
        ToriRSServer_ContainerBind(srv, player, ids->inv_worn, ids->com_wornitems_items);

    /* The combat tab builds itself from these; nothing else sends them. */
    ToriRSServer_WorldSyncCombatVarbits(srv);

    /* Anything a script would want to say belongs in [login], which phase 7
     * runs on the next tick. There was an empty `if( !srv->scripts_ok ) {}` here
     * — the two login messages that used to be its no-content fallback moved to
     * `player/messages.rs2` and left the branch behind. Deleted rather than
     * refilled: with no pack, a login that greets you is the one thing that
     * would make an otherwise dead server look alive. */
    player->login_pending = 1;

    /*
     * 5b. The social burst — the second half of the reference's `player_login`
     *     friend-server message (FriendServer.ts:136-141), whose first half
     *     (registering presence) ran at step 0 above.
     *
     *     It is here, after the panels are mounted, because the friends panel
     *     builds every row from the *client's* store on its onload: a store
     *     already populated when 429 mounts draws rows on the first paint
     *     instead of waiting for a repaint the friend-transmit channel does not
     *     exist to deliver yet (FRIENDS_PRIVATE_CHAT.md §4.3).
     */
    ToriRSServer_WorldSocialLogin(player);

    /* 6. The local player was placed in step 1b; now spawn the npcs and close
     *    the login tick. */
    ToriRSServer_SendNpcInfo(player);

    /*
     * 7. Music.
     *
     * The real server picks a track from the region the player is standing in;
     * this mock has no region-to-music table, so it sends one track on login.
     * That is not authenticity, it is *reachability*: until something sends
     * MIDI_SONG the entire music path -- the packed-MIDI unpacker, the
     * soundbank loader, the synth, the stream -- is unreachable from a running
     * client, and a subsystem nothing can reach is a subsystem nobody notices
     * is broken. Override with TORIRSSERVER_SONG=<id>, or TORIRSSERVER_SONG=-1 for none.
     */
    {
        const char* override = getenv("TORIRSSERVER_SONG");
        int song = override ? atoi(override) : 0;
        if( song >= 0 )
        {
            player->music_track = song;
            ToriRSServer_SendMidiSong(player, song);
            ToriRSServer_TicklogMusic(srv, player, song, TORIRSSERVER_TICKLOG_MUSIC_LOGIN);
        }
    }

    /*
     * 7b. The ambient bed is NOT sent here.
     *
     * It used to be, unconditionally, on the same reachability argument as the
     * song above -- and that made it a property of the *session* rather than of
     * the place, which is wrong in a way a login-time send cannot express: the
     * bed then played under every square the player ever stood on, including a
     * foreign rev-727 region whose ambience is carried entirely by its own loc
     * emitters. Two soundscapes, one of them from the wrong game.
     *
     * So it hangs off the map-square latch instead, beside the music that is
     * keyed the same way -- see `ToriRSServer_AmbientEnterRegion`. The latch fires
     * for the first time on the login tick (both `last_map_*` are -1), so the
     * path stays exactly as reachable as it was.
     */

    ToriRSServer_SendTickEnd(player);
}

/*
 * Every transmitted varp the player holds that is not zero, as the login
 * states a returning character's: the client starts a session with a zeroed
 * table (and a re-attach zeroes it with VARP_RESET first), so a zero is
 * already agreed and anything else has to be said.
 */
static void
world_send_varps_full(struct ToriRSServerPlayer* player)
{
    for( int slot = 0; slot < TORIRSSERVER_VARP_SLOTS; slot++ )
    {
        int const varp = ToriRSServer_VarpAtSlot(slot);
        const struct ToriRSServerVarpDef* def;
        int32_t value;

        if( varp < 0 )
            continue;
        value = ToriRSServer_Varp(player, varp);

        if( value == 0 )
            continue;
        def = ToriRSServer_ContentVarp(varp);
        if( !def || !def->transmit )
            continue;
        if( value >= -128 && value <= 127 )
            ToriRSServer_SendVarpSmall(player, varp, (int)value);
        else
            ToriRSServer_SendVarpLarge(player, varp, (int)value);
    }
}

void
ToriRSServer_WorldDetachPlayer(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    assert(srv);
    assert(player);
    assert(player->world == srv);
    (void)srv;
    assert(player->active);
    assert(player->session);
    /* Nothing sent from here reaches anyone; a re-attach continues the file. */
    ToriRSServer_RecordingPark(player);
    player->session = NULL;
    player->detached = 1;
    /* A scene barrier waits on a client's MAP_BUILD_COMPLETE, and
     * phase_players skips the player holding one: with no client to send it,
     * a detached player would stand frozen -- no step, no queue, no swing --
     * until it came back. The re-attach rebuilds the scene anyway. (A login
     * whose own burst never finished is removed, not detached: the host.) */
    player->rebuild_scene_pending = 0;
    if( player->resume_burst )
    {
        player->resume_burst = 0;
        player->login_scene_pending = 0;
    }
    fprintf(stderr,
            "torirsserver: %s lost its connection (pid %d); stays in the world until it "
            "reconnects or the idle logout\n",
            player->display_name, player->pid);
}

/*
 * The re-attach's half of the reference's onReconnect that needs the client's
 * scene: run off the barrier's MAP_BUILD_COMPLETE on revision 239+, at once
 * before it. In onReconnect's order -- varps, invs, stats, the run orb --
 * after the local actor and the modal, which is what the client is told
 * first on a login too (ToriRSServer_WorldLoginFinish, 1b).
 */
static void
world_resume_finish(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;

    ToriRSServer_WorldSetActive(srv, player);
    ToriRSServer_SendSetActiveWorld(player);
    ToriRSServer_SendUpdatePid(player, player->pid);
    /* The client dropped every entity, its own among them: it needs the
     * appearance and the move speed again. Left on the masks rather than
     * cleared after this send, because every other observer reads the same
     * masks this tick and may still be owed a change made while it was away. */
    player_move_speed_sync(player);
    player->masks |= TORIRSSERVER_PMASK_APPEARANCE;
    ToriRSServer_SendPlayerInfo(player);

    /* The reference closes the modal on a reconnect (Player.onReconnect,
     * `closeModal()`): whatever a script opened or changed in it while the
     * client was away never reached it. */
    ToriRSServer_WorldCloseModal(srv);

    /*
     * The interface tree, restated whole (IF_RESYNC_V2: the root, every mount,
     * every event range; the client reconciles, closing what it holds that is
     * not stated and opening what it lacks). The client keeps its tree across
     * the lost link, and what the server sent while the link was dying never
     * reached it: the welcome screen's Play, pressed in the last few hundred
     * milliseconds of a link, switched the root to the layout here and the
     * client stayed on toplevel_display -- a root that draws one black
     * rectangle -- for the rest of the session, interface and world alike
     * (an N100 cold load and the Mac rig, 2026-12-02,
     * logs/taskq/world_cpu_copy/BLACK_NOTES.md). Not one of ~1,200 RSProx
     * login sessions carries an IF_RESYNC: Jagex sends it where a login burst
     * cannot be the state, which a reconnect is.
     */
    ToriRSServer_SendIfResyncV2(player);

    /*
     * The minimap and the world menu's ops, as the server last left them. A
     * cutscene locks both (MINIMAP_TOGGLE 2, HIDE*OPS 1) and unlocks them at
     * its end; a link lost inside the scene missed the unlock, and the client
     * kept no minimap and no Talk-to / Open / Take for the rest of the
     * session (the canoe ride, live 2026-12-02: the lock at [861], the unlock
     * at [888] to a detached player, the re-attach at [922]). A scene still
     * running at the re-attach is restated locked, and unlocks as usual.
     */
    ToriRSServer_SendMinimapToggle(player, player->minimap_toggle_sent);
    ToriRSServer_SendHideOps(player, PKT_NAME_HIDENPCOPS, player->hide_npc_ops_sent);
    ToriRSServer_SendHideOps(player, PKT_NAME_HIDELOCOPS, player->hide_loc_ops_sent);
    ToriRSServer_SendHideOps(player, PKT_NAME_HIDEOBJOPS, player->hide_obj_ops_sent);

    /* `ResetClientVarCache` and every transmitted varp: a varp a script moved
     * back to zero while nobody was listening must reach zero here too. */
    ToriRSServer_Send(player, PKT_NAME_VARP_RESET, NULL, 0, 0);
    world_send_varps_full(player);
    ToriRSServer_WorldSyncCombatVarbits(srv);

    /* `refreshInvs()`: every container this player is shown, in full on the
     * next flush, as a fresh bind would send it. */
    for( int i = 0; i < TORIRSSERVER_CONTAINER_MAX; i++ )
    {
        struct ToriRSServerContainer* row = &player->containers[i];

        if( !row->used )
            continue;
        for( int l = 0; l < row->listener_count; l++ )
            if( row->listeners[l].player == player )
                row->listeners[l].first_seen = 1;
    }

    for( int stat = 0; stat < TORIRSSERVER_STAT_COUNT; stat++ )
        ToriRSServer_SendStat(
            player,
            stat,
            player->stat_level[stat],
            player->stat_xp_tenths[stat] / 10,
            player->stat_boosted[stat]);
    player->run_energy_sent = player->run_energy;
    ToriRSServer_SendRunEnergy(player, player->run_energy_sent);
    player->run_weight_sent = player_weight_grams(player) / 1000;
    ToriRSServer_SendRunWeight(player, player->run_weight_sent);

    /* The client dropped its friends chat, clans and offers with the session
     * (RS_CS2Host_ResetSocialForLogin); presence never left. */
    ToriRSServer_WorldSocialLogin(player);
    ToriRSServer_SendNpcInfo(player);
    ToriRSServer_SendTickEnd(player);
}

void
ToriRSServer_WorldAttachPlayer(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerSession* session)
{
    struct ToriRSServer* srv;

    assert(player);
    assert(session);
    assert(player->active);
    assert(!player->session);
    srv = player->world;
    player->session = session;
    player->detached = 0;
    player->logout_requested = 0;
    player->logout_trigger_ran = 0;
    memcpy(player->session_seed, session->seed, sizeof(player->session_seed));
    player->client_type = session->client_type;
    player->platform_type = session->platform_type;
    /* Coming back to the tab is the person at the client: the idle clock
     * restarts here, as it would for a click. */
    player->last_input_tick = (int32_t)srv->tick;
    player->last_response_tick = (int32_t)srv->tick;
    player->last_connected_tick = (int32_t)srv->tick;
    ToriRSServer_WorldSetActive(srv, player);

    /*
     * Forget what the old client was told about the world. Its entities and
     * scene went with the session; what the server still believes it holds
     * would otherwise be deltas against nothing. The level-change reset is
     * that for npcs, zones and players; the rest is what it leaves: the npc
     * slot names, the arrow, the world entities, the self entry (which
     * RECONNECT_OK puts back).
     */
    ToriRSServer_WorldPlayerLevelChanged(player);
    ToriRSServer_PidSetClear(&player->player_tracked);
    ToriRSServer_SlotMapReset(player);
    ToriRSServer_HintArrowReset(player);
    player->wev_tracked_count = 0;
    memset(player->deck_serial, 0, sizeof(player->deck_serial));

    /* The parked recording continues, and RECONNECT_OK is its next record. */
    ToriRSServer_RecordingLogin(player, 1);
    /* The new client kept its widgets but not what it was told about halted
     * zones: App_NetSessionReset forgets the debug state with the scene. */
    if( srv->debug )
        ToriRSServer_DebugPlayerConnected(srv, player->pid);
    /* Before any game packet: the response is read raw, and it carries the
     * player-info init that seeds where the client stands. */
    player->login_reconnect = 1;
    if( session->reconnect )
    {
        ToriRSServer_SendReconnectOk(player);
        session->reconnect = 0;
    }
    else
        ToriRSServer_SessionSendLoginOk(session);
    /* Any barrier left from the old client is superseded by this rebuild: a
     * stale one would eat the MAP_BUILD_COMPLETE the resync waits for. */
    player->rebuild_scene_pending = 0;

    /* The client forces this rebuild whatever zone it names (its session
     * reset does), and on 239+ holds everything behind it until it has built
     * the scene; the resync waits on the same barrier a login does. */
    ToriRSServer_SendRebuild(player);
    player->rebuild_pending = 0;
    if( srv->wire && srv->wire->revision >= 239 )
    {
        player->login_scene_pending = 1;
        player->resume_burst = 1;
        return;
    }
    world_resume_finish(player);
}

/* ------------------------------------------------------------------ */
/* The tick                                                            */
/* ------------------------------------------------------------------ */

/*
 * Eleven phases, in the order LostCity's World.cycle() runs them.
 *
 * The order is not decoration. It is what decides, for example, that a script
 * suspended in phase 5 cannot resume in the same tick, that an npc spawned in
 * phase 4 gets its [ai_spawn] in the *next* tick's phase 3, and that a scene
 * rebuild is computed (9) before anything is encoded (10). Matching it means
 * behaviour ports across from the reference instead of being re-derived.
 *
 * Several phases are empty until the feature that fills them lands. They exist
 * now anyway: an empty named phase says where the work goes, whereas an absent
 * one invites putting it in whichever phase happens to be nearby.
 */

/*
 * TORIRS_SERVER_BREAKDOWN=<ms>: split one world tick by phase, and phase 5 by
 * the step inside it, printing the split when the tick exceeds <ms>.
 *
 * The embedded server shares the client's frame thread, so a slow tick is a
 * dropped frame -- and the tick is a 600 ms heartbeat that lands on one frame
 * in thirty, which is exactly the shape of a spike that disappears into the
 * averages. Off unless the variable is set: an unconditional write on a path
 * this hot costs more than what it measures (see app_world_spawn_npc_now).
 */
enum
{
    TICK_BD_PHASES = 13
};

enum
{
    PP_SCRIPTS,
    PP_FACE,
    PP_LOCKED,
    PP_INTERACT_PRE,
    PP_ADVANCE,
    PP_INTERACT_POST,
    PP_TAIL,
    PP_COUNT
};

static int g_tick_bd_init;
static int g_tick_bd_on;
/* g_tick_bd_ms and g_tick_bd_out are declared above world_window_scene_build. */
static uint64_t g_pp[PP_COUNT];

/* Two costs that cut across the phases rather than sitting inside one: script
 * dispatch (torirs_server_scripts.c) and the collision flood every route runs
 * (collision_map.c). Both are accumulated at their own source and zeroed here
 * per tick, so they overlap the phase columns instead of adding to them. */
extern uint64_t g_ToriRSServer_ScriptUs;
extern int g_ToriRSServer_ScriptRuns;
extern uint64_t g_ToriRSServer_ScriptSlowUs;
extern char g_ToriRSServer_ScriptSlowName[96];
extern uint64_t g_collision_route_us;
extern int g_collision_route_calls;
extern int g_collision_route_tiles;
/* g_ssvm_ops / g_ssvm_op_us / g_ssvm_op_hits are declared by ssvm.h. */

/*
 * TORIRS_SERVER_BREAKDOWN_LOG=<path> sends the split to a buffered file instead
 * of stderr, which is what makes a threshold of 0 usable: on Windows stderr is
 * unbuffered and one write costs about 6 ms, so logging every tick to it would
 * cost more than the tick measures and would land that cost on exactly the
 * frames under study. To a file it is free, and a whole run's ticks can be
 * ranked afterwards rather than fished for one spike at a time.
 */
static int
tick_bd_on(void)
{
    if( !g_tick_bd_init )
    {
        char const* v = getenv("TORIRS_SERVER_BREAKDOWN");
        char const* path = getenv("TORIRS_SERVER_BREAKDOWN_LOG");

        g_tick_bd_init = 1;
        if( path && path[0] )
            g_tick_bd_out = fopen(path, "w");
        g_tick_bd_ms = (v && v[0]) ? atoi(v) : 0;
        /* A log path on its own means every tick; a threshold on its own means
         * stderr and only the slow ones. Neither set is off. */
        g_tick_bd_on = g_tick_bd_out != NULL || g_tick_bd_ms > 0;
        if( !g_tick_bd_out )
            g_tick_bd_out = stderr;
    }
    return g_tick_bd_on;
}

static uint64_t
tick_bd_now_us(void)
{
    struct timespec ts;

    if( clock_gettime(CLOCK_MONOTONIC, &ts) != 0 )
        return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* Accumulate into g_pp[slot] and restamp the cursor. `on` is hoisted by the
 * caller so the getenv-backed gate is read once per player, not once per step. */
#define PP_MARK(on, cursor, slot)                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( on )                                                                                   \
        {                                                                                          \
            uint64_t pp_now = tick_bd_now_us();                                                    \
            g_pp[slot] += pp_now - (cursor);                                                       \
            (cursor) = pp_now;                                                                     \
        }                                                                                          \
    } while( 0 )

/*
 * The linger clock: reclaim instances whose whole linger group has been empty
 * of players for their linger count (60s by default — see
 * TORIRSSERVER_MAPINSTANCE_LINGER_DEFAULT).
 *
 * This is what stands where the immediate release in
 * `ToriRSServer_WorldRemovePlayer` used to be: an abandoned encounter keeps its
 * map, its npcs and its instance registers for the linger window, so a session
 * that dropped mid-fight can log back in *inside* it and content can restart
 * the encounter ([login] finds the player standing in a live instance). Only
 * after the window does the engine take it all back, with the same
 * `ToriRSServer_WorldMapInstanceFree` teardown every other release uses.
 *
 * Occupancy is computed here rather than in the registry because who is
 * standing where is the world's knowledge. It is judged per linger GROUP: a
 * raid lobby that is empty for the whole fight (ToA's Nexus) and a satellite
 * map nobody stands in between visits (Sotetseg's shadow realm) must live as
 * long as the room their party is actually in.
 */
static void
world_mapinstance_linger(struct ToriRSServer* srv)
{
    int occupied[TORIRSSERVER_MAPINSTANCE_MAX + 1] = { 0 };

    for( int i = 0; i < srv->player_count; i++ )
    {
        const struct ToriRSServerPlayer* player = &srv->players[i];
        int handle;

        if( !player->active )
            continue;
        handle = ToriRSServer_MapInstanceFind(player->x, player->z);
        if( handle )
            occupied[handle] = 1;
    }
    for( int handle = 1; handle <= TORIRSSERVER_MAPINSTANCE_MAX; handle++ )
    {
        int group = ToriRSServer_MapInstanceLingerGroup(handle);
        int group_occupied = occupied[handle];

        if( group )
        {
            for( int other = 1; other <= TORIRSSERVER_MAPINSTANCE_MAX && !group_occupied;
                 other++ )
            {
                if( occupied[other] && ToriRSServer_MapInstanceLingerGroup(other) == group )
                    group_occupied = 1;
            }
        }
        if( ToriRSServer_MapInstanceLingerTick(handle, group_occupied) )
        {
            if( getenv("TORIRSSERVER_VERBOSE") )
                fprintf(stderr,
                        "torirsserver: map instance %d empty past its linger; released\n",
                        handle);
            ToriRSServer_WorldMapInstanceFree(srv, handle);
        }
    }
}

/** 1. World script queue (world_delay), delayed obj spawns, npc hunt. */
static void
phase_world(struct ToriRSServer* srv)
{
    /* A world pause holds the world's own scripts too. */
    if( !srv->debug_halt || srv->debug_halt->world_holds == 0 )
        ToriRSServer_ScriptsResumeWorld(srv);
    ToriRSServer_CombatRespawnTick(srv);
    /* No instance is released while anything is halted: a held script or a
     * paused zone may be inside it, and the linger only waits longer. */
    if( !srv->debug_halt || !srv->debug_halt->any )
        world_mapinstance_linger(srv);
}

/*
 * A queued packet: [int name][int len][len bytes]. The ints are copied, not
 * cast, because a record starts wherever the previous one's bytes ended.
 */
enum
{
    WORLD_INPUT_HEADER = 2 * (int)sizeof(int)
};

/*
 * The device lock (net/torirs_control.h, DEVICE_POLICY..SETTING_REQUEST).
 *
 * The client reports the web page's device score once per connection; below
 * TORIRS_DEVICE_LOW_SCORE_X10 the device is locked to fixed mode at rs289's
 * 765x503, and this server -- not the client -- is what refuses the way out:
 * a WINDOW_STATUS asking for resizable (handle_window_status) and a
 * SETTING_REQUEST for a different render size (below).
 */
static void
world_device_send_policy(struct ToriRSServerPlayer* player)
{
    uint8_t payload[TORIRS_CONTROL_DEVICE_POLICY_BYTES];
    int const locked = player->device_locked;
    int const len = torirs_control_device_policy_encode(
        locked, locked ? TORIRS_DEVICE_LOCK_WIDTH : 0, locked ? TORIRS_DEVICE_LOCK_HEIGHT : 0,
        payload);

    ToriRSServer_SendControl(player, TORIRS_CONTROL_DEVICE_POLICY, payload, len);
}

/* In the tick (phase_clients_in), where the gameframe may change. A locked
 * player in Resizable is moved to Fixed. The mode is the player's saved
 * Display choice (client_layout_mode), so a locked device's Fixed is what the
 * save keeps; a faster device's player picks Resizable again there. During
 * the login scene the latch is enough: WorldLoginFinish opens the gameframe
 * the mode names. */
static void
world_device_apply(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    int32_t args[1];

    player->device_report_pending = 0;
    player->device_locked = torirs_device_locked(player->device_score_x10);
    if( srv->verbose )
        fprintf(stderr, "torirsserver: device score %d.%d: %s\n", player->device_score_x10 / 10,
                player->device_score_x10 % 10, player->device_locked ? "locked" : "free");
    world_device_send_policy(player);
    if( !player->device_locked || player->client_layout_mode == 0 )
        return;
    player->client_layout_mode = 0;
    if( player->login_scene_pending || player->rebuild_scene_pending )
        return;
    ToriRSServer_WorldSetActive(srv, player);
    args[0] = 0;
    ToriRSServer_ScriptsRunProc(srv, "[proc,gameframe_set_mode]", args, 1);
}

/* A SETTING_REQUEST: the render size (device options 31 and 35) is what the
 * lock covers. Anything else, or any request from a device that is not
 * locked, is allowed -- the client asks only while it believes itself locked,
 * and the answer is the server's either way. */
static void
world_device_setting_request(
    struct ToriRSServerPlayer* player,
    int option,
    int value)
{
    uint8_t payload[TORIRS_CONTROL_SETTING_VERDICT_BYTES];
    int allowed = 1;

    if( player->device_locked && (option == 31 || option == 35) )
    {
        int const wanted = option == 35 ? TORIRS_DEVICE_LOCK_WIDTH : TORIRS_DEVICE_LOCK_HEIGHT;
        allowed = value == wanted;
    }
    ToriRSServer_SendControl(player, TORIRS_CONTROL_SETTING_VERDICT, payload,
                             torirs_control_setting_verdict_encode(option, value, allowed, payload));
    if( !allowed )
        ToriRSServer_SendMessage(player, "This device is too slow for a larger screen: it stays "
                                         "at 765x503.");
}

/*
 * A player's All Settings write (TORIRS_CONTROL_SETTINGS_VAR).
 *
 * Jagex's client applies a row in the panel and sends only the click
 * (IF_BUTTONX settings:settings_clickzone, the row's index as sub), and Jagex's
 * server applies the row again for every player: RSProx index 4632 [118] sub
 * 505, answered by VARP for option_loottracker_disabled (14879) in the same
 * tick; 31 of the 55 cached clickzone presses carry a var change back. The
 * panel's own write never leaves the client (rev-239 deob
 * Statics.method11984). This server does not apply rows from the click; the
 * client sends what the row wrote, and this decides whether a player may
 * have it.
 *
 * The bar is what a modified client could do with it: nothing but what the
 * settings panel itself can. Content's `settings_player_varbit` and
 * `settings_player_varp` enums list every var an All Settings apply hub
 * writes, with the largest value it writes there -- generated from the
 * cache's own rows and hubs by tools/settings/gen_settings_player_vars.py --
 * so a quest stage, a bank pin, a staff flag or an out-of-range value is
 * refused whoever asks. No staff test: this is an ordinary player's panel.
 *
 * Read once into two dense maps (largest value + 1; 0 = not a settings var),
 * reloaded when the pack's enum changes, as quest_progress_map_load does.
 */
enum
{
    SETTINGS_VARBITS = 0x10000
};

static int32_t g_settings_varbit_max1[SETTINGS_VARBITS];
/* Indexed by varp slot (ToriRSServer_VarpSlot). */
static int32_t g_settings_varp_max1[TORIRSSERVER_VARP_SLOTS];
static const struct ToriRSServerEnumDef* g_settings_from[2];
static int g_settings_count[2] = { -1, -1 };

static void
settings_map_load(
    const char* symbol,
    int which,
    int32_t* map,
    int capacity,
    int keys_are_varps)
{
    const struct ToriRSServerEnumDef* def = ToriRSServer_ContentEnum(symbol);
    int count = def ? def->count : 0;

    assert(symbol);
    assert(map);
    if( def == g_settings_from[which] && count == g_settings_count[which] )
        return;
    memset(map, 0, sizeof(int32_t) * (size_t)capacity);
    for( int i = 0; i < count; i++ )
    {
        int const key =
            keys_are_varps ? ToriRSServer_VarpSlot(def->values[i].key) : def->values[i].key;

        assert(key >= 0);
        assert(key < capacity);
        assert(def->values[i].value >= 0);
        map[key] = def->values[i].value + 1;
    }
    if( !def )
        fprintf(stderr, "torirsserver: the pack has no %s enum: every All Settings write is "
                        "refused (content's settings_player_vars.enum)\n", symbol);
    g_settings_from[which] = def;
    g_settings_count[which] = count;
}

enum ToriRSServerSettingsVerdict
ToriRSServer_SettingsVarWrite(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int kind,
    int var,
    int value)
{
    enum ToriRSServerSettingsVerdict verdict = TORIRSSERVER_SETTINGS_REFUSED_VAR;
    int32_t max1 = 0;
    int carrier = -1;
    char label[TORIRSSERVER_TICKLOG_LABEL_MAX];
    char const* kind_name = kind == TORIRS_CONTROL_SETTINGS_VARP ? "varp" : "varbit";

    assert(srv);
    assert(player);
    /* kind, var and value are the wire's: a modified client's are refused
     * here, never asserted on. */
    if( kind == TORIRS_CONTROL_SETTINGS_VARBIT )
    {
        int startbit;
        int endbit;

        settings_map_load("settings_player_varbit", 0, g_settings_varbit_max1, SETTINGS_VARBITS, 0);
        if( var >= 0 && var < SETTINGS_VARBITS &&
            ToriRSServer_VarbitRange(var, &carrier, &startbit, &endbit) )
            max1 = g_settings_varbit_max1[var];
        else
            carrier = -1;
    }
    else if( kind == TORIRS_CONTROL_SETTINGS_VARP )
    {
        settings_map_load("settings_player_varp", 1, g_settings_varp_max1, TORIRSSERVER_VARP_SLOTS,
                          1);
        if( ToriRSServer_VarpSlot(var) >= 0 )
        {
            carrier = var;
            max1 = g_settings_varp_max1[ToriRSServer_VarpSlot(var)];
        }
    }

    if( max1 > 0 )
        verdict = value >= 0 && value <= max1 - 1 ? TORIRSSERVER_SETTINGS_APPLIED
                                                  : TORIRSSERVER_SETTINGS_REFUSED_VALUE;
    if( verdict == TORIRSSERVER_SETTINGS_APPLIED )
    {
        ToriRSServer_WorldSetActive(srv, player);
        if( kind == TORIRS_CONTROL_SETTINGS_VARBIT )
            ToriRSServer_VarbitSetOn(srv, player, var, value);
        else
            ToriRSServer_WorldSetVarpOn(srv, player, var, value);
    }
    else
    {
        fprintf(stderr, "torirsserver: %s's settings write refused: %s %d = %d (%s)\n",
                player->display_name, kind_name, var, value,
                verdict == TORIRSSERVER_SETTINGS_REFUSED_VAR
                    ? "not a var any All Settings row writes"
                    : "a value no All Settings row writes there");
        /* The client already shows the refused value: send the server's
         * back over it. Marking transmits the varp as it stands, and only
         * where content transmits it at all. */
        if( ToriRSServer_VarpSlot(carrier) >= 0 )
            ToriRSServer_WorldMarkVarp(player, carrier);
    }

    snprintf(label, sizeof(label), "[settings %s %d = %d %s]", kind_name, var, value,
             verdict == TORIRSSERVER_SETTINGS_APPLIED ? "applied" : "refused");
    ToriRSServer_TicklogInput(srv, player, -2, 0, -1, label);
    if( getenv("TORIRSSERVER_SETTINGS_DEBUG") && verdict == TORIRSSERVER_SETTINGS_APPLIED )
        fprintf(stderr, "settings: %s %d = %d (player %s)\n", kind_name, var, value,
                player->display_name);
    return verdict;
}

/* The tick's half of a SETTINGS_VAR frame (TORIRSSERVER_INPUT_SETTINGS_VAR). */
static void
world_settings_var_in(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const uint8_t* payload,
    int len)
{
    assert(srv);
    assert(player);
    assert(payload);
    assert(len == TORIRS_CONTROL_SETTINGS_VAR_BYTES);
    (void)len;
    ToriRSServer_SettingsVarWrite(srv, player, (int)torirs_control_get_u32(payload),
                                  (int)torirs_control_get_u32(payload + 4),
                                  (int)torirs_control_get_u32(payload + 8));
}

void
ToriRSServer_WorldControlIn(
    struct ToriRSServerPlayer* player,
    int type,
    const uint8_t* payload,
    int len)
{
    assert(player);
    assert(len >= 0);
    assert(len == 0 || payload);
    if( type == TORIRS_CONTROL_DEVICE_REPORT && len == TORIRS_CONTROL_DEVICE_REPORT_BYTES )
    {
        uint32_t const score = torirs_control_get_u32(payload);

        player->device_score_x10 = score > 100000u ? 100000 : (int)score;
        player->device_report_pending = 1;
        return;
    }
    if( type == TORIRS_CONTROL_SETTING_REQUEST && len == TORIRS_CONTROL_SETTING_REQUEST_BYTES )
    {
        world_device_setting_request(player, (int)torirs_control_get_u32(payload),
                                     (int)torirs_control_get_u32(payload + 4));
        return;
    }
    /* Applied in the tick, in order with the packets read before and after it
     * (phase_clients_in). The session asked for room before it read the
     * escape, and a settings frame is far smaller than that. */
    if( type == TORIRS_CONTROL_SETTINGS_VAR && len == TORIRS_CONTROL_SETTINGS_VAR_BYTES )
    {
        ToriRSServer_WorldInput(player, TORIRSSERVER_INPUT_SETTINGS_VAR, payload, len);
        return;
    }
    /* The script debugger's menu rows: through the tick too, where the
     * server is at hand and the player's permission can be asked. */
    if( type == TORIRS_CONTROL_DEBUG_REQ && len == TORIRS_CONTROL_DEBUG_REQ_BYTES )
    {
        ToriRSServer_WorldInput(player, TORIRSSERVER_INPUT_DEBUG_REQ, payload, len);
        return;
    }
    fprintf(stderr, "torirsserver: <- control %s (%d) of %d bytes not understood; dropped\n",
            torirs_control_type_name(type), type, len);
}

int
ToriRSServer_WorldInputRoom(
    const struct ToriRSServerPlayer* player,
    int len)
{
    assert(player);
    assert(len >= 0);
    return player->input_queue_len + WORLD_INPUT_HEADER + len <= TORIRSSERVER_INPUT_QUEUE_BYTES;
}

void
ToriRSServer_WorldInput(
    struct ToriRSServerPlayer* player,
    int name,
    const uint8_t* payload,
    int len)
{
    uint8_t* at;

    assert(player);
    assert(len >= 0);
    assert(len == 0 || payload);
    assert(ToriRSServer_WorldInputRoom(player, len));
    if( player->input_queue_len + WORLD_INPUT_HEADER + len > player->input_queue_capacity )
    {
        int capacity = player->input_queue_capacity ? player->input_queue_capacity : 256;

        while( capacity < player->input_queue_len + WORLD_INPUT_HEADER + len )
            capacity *= 2;
        if( capacity > TORIRSSERVER_INPUT_QUEUE_BYTES )
            capacity = TORIRSSERVER_INPUT_QUEUE_BYTES;
        player->input_queue = ToriMem_Realloc(ToriMem_ServerPlayers(), player->input_queue,
                                              (size_t)capacity);
        assert(player->input_queue);
        player->input_queue_capacity = capacity;
    }
    at = player->input_queue + player->input_queue_len;
    memcpy(at, &name, sizeof(int));
    memcpy(at + sizeof(int), &len, sizeof(int));
    if( len > 0 )
        memcpy(at + WORLD_INPUT_HEADER, payload, (size_t)len);
    player->input_queue_len += WORLD_INPUT_HEADER + len;
}

/**
 * 2. The clients' packets, handled inside the tick (LostCity World.cycle:
 * processClientsIn, after the world queue and before the npcs).
 *
 * The socket drain stays in the host loop between ticks; what it decodes waits
 * in each player's input queue (ToriRSServer_WorldInput) and is handled here,
 * player by player in pid order, each player's packets in the order they came.
 * So a script a packet starts runs on this tick's clock and its output leaves
 * with this tick's.
 *
 * The records here when the phase begins are this tick's. A handler forwards a
 * packet with ToriRSServer_WorldHandle rather than queueing it, but anything
 * queued while the drain runs is kept, in order, for the next tick.
 */
static void
phase_clients_in(struct ToriRSServer* srv)
{
    for( int pid = 0; pid < srv->player_count; pid++ )
    {
        struct ToriRSServerPlayer* player = &srv->players[pid];
        uint8_t* records = player->input_queue;
        int const capacity = player->input_queue_capacity;
        int const len = player->input_queue_len;
        int at = 0;

        if( player->active && player->device_report_pending )
            world_device_apply(srv, player);
        if( !player->active || len == 0 )
            continue;
        /* Take this tick's records off the player before handling them. A
         * handler that queues more input lands it in a fresh buffer, so the
         * one being read here never moves under the payload pointer it was
         * handed. */
        player->input_queue = NULL;
        player->input_queue_len = 0;
        player->input_queue_capacity = 0;
        /* Halted by the script debugger: what the client sent is dropped, not
         * kept for later -- a click made while frozen is not a click the
         * player would expect to land when the zone resumes. */
        int const halted = TORIRSSERVER_DEBUG_HALTED(srv, player->x, player->z, player->level);

        while( at < len && player->active )
        {
            int name;
            int body;

            assert(at + WORLD_INPUT_HEADER <= len);
            memcpy(&name, records + at, sizeof(int));
            memcpy(&body, records + at + sizeof(int), sizeof(int));
            at += WORLD_INPUT_HEADER;
            assert(body >= 0);
            assert(at + body <= len);
            /* An admin standing in the zone they stopped can still let it
             * go: the debugger's own rows are read, the rest is dropped. */
            if( name == TORIRSSERVER_INPUT_DEBUG_REQ )
                ToriRSServer_DebugGameRequest(srv, player, records + at, body);
            else if( halted )
                ;
            else if( name == TORIRSSERVER_INPUT_SETTINGS_VAR )
                world_settings_var_in(srv, player, records + at, body);
            else
                ToriRSServer_WorldHandle(player, name, body > 0 ? records + at : NULL, body);
            at += body;
        }
        /* A player who left mid-drain has nothing more to say. Otherwise what
         * arrived behind this tick's records waits for the next tick; with
         * nothing behind them the drained buffer is kept for reuse. */
        if( !player->active )
        {
            ToriRSServer_WorldInputFree(player);
            ToriMem_Free(ToriMem_ServerPlayers(), records);
        }
        else if( player->input_queue_len == 0 )
        {
            ToriMem_Free(ToriMem_ServerPlayers(), player->input_queue);
            player->input_queue = records;
            player->input_queue_capacity = capacity;
        }
        else
            ToriMem_Free(ToriMem_ServerPlayers(), records);
    }
}

void
ToriRSServer_WorldInputFree(struct ToriRSServerPlayer* player)
{
    assert(player);
    ToriMem_Free(ToriMem_ServerPlayers(), player->input_queue);
    player->input_queue = NULL;
    player->input_queue_len = 0;
    player->input_queue_capacity = 0;
}

/**
 * 3. ai_spawn / ai_despawn, queued by phase 4 and by npc_add.
 *
 * `[ai_spawn,<npc>]` is how a behaviour starts: it is where the reference's
 * npcs set their first `npc_settimer`, and without it `[ai_timer]` can never
 * fire for an npc no script has touched — which was every npc in the world,
 * because nothing else calls `npc_settimer`. The imp's wander-teleport is the
 * first behaviour that needed it and will not be the last; anything with a
 * heartbeat starts here.
 *
 * A respawn counts as a spawn. The reference re-runs `[ai_spawn]` on respawn
 * for exactly this reason — a timer set once at login would stop the first time
 * the npc died, so the behaviour would decay out of the world one death at a
 * time with nothing to point at.
 *
 * `[ai_despawn]` is not dispatched: the mock has no despawn path a script could
 * usefully act on (death goes through `[ai_queue3]`, which is where the drop
 * tables already are), and a trigger that fires from nowhere is worse than one
 * that does not fire.
 */
static void
phase_npc_events(struct ToriRSServer* srv)
{
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];

        if( !npc->active || !npc->spawn_pending )
            continue;
        npc->spawn_pending = 0;
        /* NO PLAYER behind a spawn, as behind a timer (phase_npcs; the
         * reference's ScriptRunner.init(script, npc, null)). This phase runs
         * straight after phase_clients_in, so the binding here was whichever
         * client's packet the server handled last -- a stranger's varps read
         * as the spawn's. A spawn that needs a player finds one. */
        struct ToriRSServerPlayer* saved = srv->active_player;

        ToriRSServer_WorldSetActive(srv, NULL);
        ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_AI_SPAWN, npc->type, -1, slot);
        ToriRSServer_WorldSetActive(srv, saved);
    }
}

/** 4. Every npc's turn: delays, timers, queues, then its mode. */
/*
 * A face on a player is sent again whenever the angle to him turns.
 *
 * Jagex re-sends an npc's FACE_ENTITY block (`[facing] player=`) on every tick
 * the direction from the npc's centre to the faced player's tile changes, the
 * player's tile as it stood when npcs moved (last tick's: npcs before players)
 * and the npc's own after its step; never otherwise. RSProx: the Colosseum's
 * shooters, 9,673 re-sends on a turned angle and 6 on an unchanged one over 59
 * sessions (q_faceang2.py; the misses are their dying ticks), and Stronghold
 * of Security's monsters, 148 and 6 (index 4346). Sent once and latched, our
 * javelin colossus faced the player once a life where Jagex's does 9 times.
 * Npc faces (npc versus npc) are latched as before: nothing recorded says.
 */
static void
npc_face_follow(struct ToriRSServer* srv)
{
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        const struct ToriRSServerPlayer* target;
        int pid;
        int size;
        double dx;
        double dz;
        int angle;

        if( !npc->active || npc->death_tick >= 0 )
            continue;
        pid = npc->face_entity - TORIRSSERVER_FACE_PLAYER_BASE;
        if( npc->face_entity < TORIRSSERVER_FACE_PLAYER_BASE || pid >= srv->player_count )
            continue;
        target = &srv->players[pid];
        if( !target->active || target->level != npc->level )
            continue;
        size = npc->size > 0 ? npc->size : 1;
        dx = (double)(target->x * 128 + 64) - (double)(npc->x * 128 + size * 64);
        dz = (double)(target->z * 128 + 64) - (double)(npc->z * 128 + size * 64);
        angle = (int)(atan2(dx, dz) * 1024.0 / 3.14159265358979323846) & 2047;
        if( npc->masks & TORIRSSERVER_NMASK_FACE_ENTITY )
        {
            npc->face_sent_angle = angle;
            continue;
        }
        if( angle != npc->face_sent_angle )
        {
            npc->face_sent_angle = angle;
            npc->masks |= TORIRSSERVER_NMASK_FACE_ENTITY;
        }
    }
}

/*
 * Facing goes out once per turn, as the turn ended, and only when it changed.
 *
 * The reference derives FACE_ENTITY from the target at the END of the npc's
 * turn (`Npc.turn` -> `setFaceEntity`, which masks only on a change). Ours
 * writes the latch where each step decides it, so a turn that takes a target
 * and drops it again -- a guard's timer re-taking the player, then its swing
 * refused single-way (`npc_setmode(null)`) -- masked twice and shipped a
 * reset every tick it waited. Jagex sends that reset once ([9647]) and then
 * nothing while the guard stays refused ([9648..9650]; RSProx index 4523, the
 * mill cellar). A latch that ended where it began is no change.
 */
static void
npc_face_turn_begin(struct ToriRSServer* srv)
{
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];

        npc->face_turn_start = npc->face_entity;
        /* An empty slot is left alone at the settle: an npc spawned into it
         * this phase has no turn-start latch to compare. */
        npc->face_turn_start_masked =
            !npc->active || (npc->masks & TORIRSSERVER_NMASK_FACE_ENTITY) != 0;
    }
}

static void
npc_face_settle(struct ToriRSServer* srv)
{
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];

        if( !npc->active || npc->face_turn_start_masked )
            continue;
        /* A script's own `npc_facereset` over a standing coord face is not a
         * latch that ended where it began: it is the reset Jagex sends (4629,
         * the sarcophagus mummy's glide, 5/5), and without it the client keeps
         * facing the coord. `face_coord_standing` still holds last tick's fold
         * here (phase_cleanup folds after this). A reset with nothing standing
         * changes nothing, and stays folded away like a mode's set-and-clear. */
        if( npc->face_reset_forced && npc->face_coord_standing )
            continue;
        if( npc->face_entity == npc->face_turn_start )
            npc->masks &= ~TORIRSSERVER_NMASK_FACE_ENTITY;
    }
}

static void
phase_npcs(struct ToriRSServer* srv)
{
    /* Hits that waited on a halted zone land as it resumes, before anyone
     * there takes a turn. */
    ToriRSServer_DebugDeliverHits(srv);
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        if( !srv->npcs[slot].active )
            continue;
        /* Halted by the script debugger: no turn at all (advance_npcs skips it
         * too). turn_began_tick is left stale on purpose; nothing reads it for
         * an npc that took no turn. */
        if( TORIRSSERVER_DEBUG_HALTED(srv, srv->npcs[slot].x, srv->npcs[slot].z,
                                      srv->npcs[slot].level) )
        {
            ToriRSServer_DebugFreezeNpc(srv, &srv->npcs[slot]);
            continue;
        }
        /* Resume before anything else: a delayed npc is busy, and starting a
         * second script on it would interleave two sets of writes.
         *
         * There used to be a second `[ai_timer]` drain here as well
         * (`ToriRSServer_ScriptsProcessNpcTimer`), reading a `ToriRSServerNpc.timer_script`
         * that was written in exactly one place and only ever to -1 — so it could
         * never run. The live drain is in `advance_npcs`, which resolves the
         * trigger by npc type. */
        ToriRSServer_ScriptsResumeNpc(srv, slot);
        /* The turn's one validity question (`Npc.turn()` asks `isValid()`
         * once, after the resume): the combat swing below may move
         * `delayed_until`, and the timers and queue in `advance_npcs` belong
         * to the turn the swing was made in. */
        srv->npcs[slot].turn_began_tick = srv->tick;
        srv->npcs[slot].turn_began_delayed = srv->tick < srv->npcs[slot].delayed_until;
        /* A dying npc's death step is not a turn: it runs here, first. Its
         * combat swing is in its turn, after its timers and queue
         * (advance_npcs). */
        if( srv->npcs[slot].death_tick >= 0 )
            ToriRSServer_CombatNpcTick(srv, slot);
    }
    npc_face_turn_begin(srv);
    advance_npcs(srv);
    npc_face_settle(srv);
    /* After combat and modes have claimed facing: clear idle latches
     * (LostCity setFaceEntity with no pathing target). */
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];

        if( !npc->active )
            continue;
        /* A dying npc's face belongs to its death stages: the blow leaves the
         * latch and DEATH_QUEUED (D+1) clears it with the death sequence, so a
         * clear here would send the reset on the blow's own tick (RSProx: the
         * Colosseum's shamans 272/276 on the death seq's tick). */
        if( npc->death_tick >= 0 )
            continue;
        /*
         * A familiar is never "idle facing nobody" — it attends its owner.
         *
         * `ToriRSServer_NpcFaceClearIfIdle` keeps the latch for a combat target
         * or a player-facing MODE (>= PLAYERESCAPE), and `playerfollow` is one
         * of those, so a heeling familiar was already covered by `npc_run_mode`.
         * Mode `none` is not: it means "nothing owns this npc's movement", which
         * is exactly where a familiar is parked between a targeted special's
         * approach and its next order — and there the clear branch fired and
         * shipped "face nobody", permanently, because nothing re-derives a
         * latch for a modeless npc.
         *
         * So an owned npc with no fight re-latches onto its owner here instead
         * of being cleared. This is also what makes the facing self-heal after
         * an `npc_facesquare` (which drops our copy of the latch, see
         * SS_OP_NPC_FACESQUARE): the next turn puts the owner back on the wire.
         *
         * Gated on having no queued waypoint. A familiar walking a route a
         * script gave it — the special's approach — is going somewhere, and
         * turning it to face the owner mid-errand would make it strafe there
         * sideways. Idle means idle.
         */
        if( npc->owner_gen != 0 && npc->combat_target < 0 &&
            npc->combat_target_npc < 0 && npc->waypoint_index < 0 )
        {
            struct ToriRSServerPlayer* owner = ToriRSServer_WorldNpcOwner(srv, npc);

            if( owner )
            {
                ToriRSServer_NpcFacePlayer(npc, owner->pid);
                continue;
            }
        }
        /* An `npc_facenpc` hold ends with the npc it names. */
        if( npc->face_hold_npc_plus1 > 0 )
        {
            const struct ToriRSServerNpc* held = &srv->npcs[npc->face_hold_npc_plus1 - 1];

            if( !held->active || held->generation != npc->face_hold_npc_gen )
                npc->face_hold_npc_plus1 = 0;
        }
        ToriRSServer_NpcFaceClearIfIdle(npc);
    }
    npc_face_follow(srv);
}

/*
 * The per-player phases, and why they are written this way.
 *
 * Each one iterates the pool and calls `ToriRSServer_WorldSetActive` before doing
 * anything, because most of what they call still reaches the player through the
 * world. That is the residue of the single-player era: the loop is what makes
 * the residue *correct* — the alternative, giving every one of those functions a
 * `ToriRSServerPlayer*`, is the same change spread over five files and can be done
 * one subsystem at a time behind this.
 *
 * The pool is iterated to `player_count` and skips inactive slots, because a
 * logout leaves a hole rather than compacting (see `ToriRSServerPlayer.pid`).
 */
#define TORIRSSERVER_FOR_EACH_PLAYER(srv, player)                                                       \
    for( int ToriRSServer_Pid_ = 0; ToriRSServer_Pid_ < (srv)->player_count; ToriRSServer_Pid_++ )                \
        if( !((player) = &(srv)->players[ToriRSServer_Pid_])->active )                                  \
        {                                                                                          \
        }                                                                                          \
        else

/*
 * LostCity PathingEntity.reorient(): after movement, face a pending loc/obj
 * fine target if we held still this tick. Pathing targets (npc/player) use
 * FACE_ENTITY and are skipped here. MUST run after advance_player so
 * steps_taken reflects this tick; client=true FACE_COORD is the only path
 * that ships loc/obj facing to watchers.
 */
static void
player_reorient(struct ToriRSServerPlayer* player)
{
    enum ToriRSServerInteractionKind kind = player->interaction.kind;

    if( kind == TORIRSSERVER_INTERACT_NPC || kind == TORIRSSERVER_INTERACT_PLAYER )
        return;
    if( player->face_target_x == -1 || player->steps_taken != 0 )
        return;

    player->face_x = player->face_target_x;
    player->face_z = player->face_target_z;
    player->face_size_x = player->face_target_size_x;
    player->face_size_z = player->face_target_size_z;
    player->masks |= TORIRSSERVER_PMASK_FACE_COORD;
    player->face_target_x = -1;
    player->face_target_z = -1;
}

/*
 * The reset a held face gets on the player's next move, run just before
 * PLAYER_INFO is written. The client keeps a square or angle face until told
 * otherwise, and Jagex tells it on the first move after one (RSProx, rev 241
 * normal-world sessions; "nothing else faced that tick" in every count):
 *   - a teleport after a square: the reset (108/113 outside a script, and in
 *     every agility obstacle: 4428 [305], [344], [375], [400]); after an
 *     angle: none (0/21; the tree's drop to plane 2, 4428 [367]);
 *   - a step after a square or angle: the reset (248/249 with no world op
 *     since; 4428 [313], [333], [356], [380]), unless a loc, obj, npc or
 *     player was clicked since, whose own face takes over (142/152 none;
 *     4428 [369], [618]).
 * Either way the move ends the hold.
 */
static void
player_face_hold(struct ToriRSServerPlayer* player)
{
    uint32_t const faces = player->masks & (TORIRSSERVER_PMASK_FACE_ENTITY |
                                            TORIRSSERVER_PMASK_FACE_COORD |
                                            TORIRSSERVER_PMASK_FACE_ANGLE);
    int const moved = player->x != player->face_hold_x || player->z != player->face_hold_z ||
                      player->level != player->face_hold_level;
    int const teleported = player->place_dirty && !player->tele_glide;

    player->face_hold_x = player->x;
    player->face_hold_z = player->z;
    player->face_hold_level = player->level;
    if( faces )
    {
        /* The block that goes out is what the client holds: the angle wins
         * over a square and a square over an entity, as the encoder picks. */
        if( faces & TORIRSSERVER_PMASK_FACE_ANGLE )
            player->face_hold = TORIRSSERVER_FACE_HOLD_ANGLE;
        else if( faces & TORIRSSERVER_PMASK_FACE_COORD )
            player->face_hold = TORIRSSERVER_FACE_HOLD_SQUARE;
        else
            player->face_hold = TORIRSSERVER_FACE_HOLD_NONE;
        player->face_hold_superseded = 0;
        return;
    }
    if( !moved && !teleported )
        return;
    if( player->face_entity == -1 &&
        (teleported ? player->face_hold == TORIRSSERVER_FACE_HOLD_SQUARE
                    : player->face_hold != TORIRSSERVER_FACE_HOLD_NONE &&
                          !player->face_hold_superseded) )
        player->masks |= TORIRSSERVER_PMASK_FACE_ENTITY;
    player->face_hold = TORIRSSERVER_FACE_HOLD_NONE;
    player->face_hold_superseded = 0;
}

/*
 * The player lets go of an entity it faced (the fight or the interaction is
 * over). What goes out depends on the player (RSProx: 1,606 releases over 31
 * sessions):
 *   - stepping this tick: the reset (697/698);
 *   - standing, with a square faced this tick or the last (a dialogue's
 *     `facesquare(npc_coord)`): that square again (Minimus's Leave, 4102
 *     [4626]; 20 Tutorial Island talks, rev 241);
 *   - standing otherwise: the angle to the entity (885 in the Colosseum's
 *     sessions; the rats and chickens of index 4289) -- `[facing] angle=`.
 * A target that is gone leaves the reset.
 */
static void
player_face_release(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int was)
{
    int x;
    int z;
    int size = 1;
    double dx;
    double dz;

    if( player_has_waypoints(player) )
        return;
    if( player->face_square_tick >= 0 && player->face_square_tick >= srv->tick - 1 )
    {
        player->masks |= TORIRSSERVER_PMASK_FACE_COORD;
        player->masks &= ~(uint32_t)TORIRSSERVER_PMASK_FACE_ENTITY;
        return;
    }
    if( was < TORIRSSERVER_FACE_PLAYER_BASE )
    {
        const struct ToriRSServerNpc* npc;

        if( was >= TORIRSSERVER_NPC_MAX )
            return;
        npc = &srv->npcs[was];
        if( !npc->active || npc->death_tick >= 0 || npc->level != player->level )
            return;
        x = npc->x;
        z = npc->z;
        size = npc->size > 0 ? npc->size : 1;
    }
    else
    {
        int const pid = was - TORIRSSERVER_FACE_PLAYER_BASE;
        const struct ToriRSServerPlayer* other;

        if( pid >= srv->player_count )
            return;
        other = &srv->players[pid];
        if( !other->active || other->level != player->level )
            return;
        x = other->x;
        z = other->z;
    }
    /* 0 south, 512 west, 1024 north, 1536 east: the way from the player's
     * centre to the entity's. */
    dx = (double)(x * 128 + size * 64) - (double)(player->x * 128 + 64);
    dz = (double)(z * 128 + size * 64) - (double)(player->z * 128 + 64);
    player->face_angle = angle_toward(dx, dz);
    player->face_angle_instant = 0;
    player->masks |= TORIRSSERVER_PMASK_FACE_ANGLE;
    player->masks &= ~(uint32_t)(TORIRSSERVER_PMASK_FACE_ENTITY | TORIRSSERVER_PMASK_FACE_COORD);
}

int
ToriRSServer_PlayerOrientation(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player)
{
    int const face = player->face_entity;
    int x;
    int z;
    int size = 1;

    assert(srv);
    assert(player);
    if( face < 0 )
        return player->orientation;
    if( face < TORIRSSERVER_FACE_PLAYER_BASE )
    {
        const struct ToriRSServerNpc* npc;

        if( face >= TORIRSSERVER_NPC_MAX )
            return player->orientation;
        npc = &srv->npcs[face];
        if( !npc->active || npc->level != player->level )
            return player->orientation;
        x = npc->x;
        z = npc->z;
        size = npc->size > 0 ? npc->size : 1;
    }
    else
    {
        int const pid = face - TORIRSSERVER_FACE_PLAYER_BASE;
        const struct ToriRSServerPlayer* other;

        if( pid >= srv->player_count )
            return player->orientation;
        other = &srv->players[pid];
        if( !other->active || other->level != player->level )
            return player->orientation;
        x = other->x;
        z = other->z;
    }
    if( x == player->x && z == player->z && size == 1 )
        return player->orientation;
    return angle_toward((double)(x * 128 + size * 64) - (double)(player->x * 128 + 64),
                        (double)(z * 128 + size * 64) - (double)(player->z * 128 + 64));
}

/*
 * The clock vars, first thing in a player's turn, as Jagex sends them: `map_clock`
 * (varp 3079) on every tick (13,604/13,604 ticks of index 1223), the milliseconds
 * and seconds past the minute (varp 3077 bits 0..9 and 10..15, beside `busy` at 16)
 * whenever they move -- every tick, 600 ms a tick -- and `date_minutes` (varp 3078)
 * on the minute itself. Written before anything else of the tick.
 *
 * One packet per field and in Jagex's order: `date_minutes` when the minute turns,
 * then varp 3077 with the milliseconds, then varp 3077 again with the seconds when
 * they move, then `map_clock` (index 4422 with the varp roots shown: [196] all
 * four, [174] three, [175] two; 1200 of 1835 ticks carry the two 3077 packets).
 * The two fields used to go out in one 3077 packet, after `map_clock` and before
 * `date_minutes`.
 */
static void
player_clock_vars(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    static int map_clock = -2;
    static int date_vars = -2;
    static int date_minutes = -2;
    long long const now = ToriRSServer_WorldRealtimeMs(srv);

    if( map_clock == -2 )
    {
        map_clock = ToriRSServer_WorldVarp("varp_map_clock");
        date_vars = ToriRSServer_WorldVarp("varp_date_vars");
        date_minutes = ToriRSServer_WorldVarp("varp_date_minutes");
    }
    if( date_minutes >= 0 )
        ToriRSServer_WorldSetVarpOn(srv, player, date_minutes, (int)(now / 60000LL));
    if( date_vars >= 0 )
    {
        uint32_t const ms = (uint32_t)(now % 1000LL);
        uint32_t const seconds = (uint32_t)((now / 1000LL) % 60LL);

        ToriRSServer_VarbitSetBitsOn(srv, player, date_vars, 0x3ffu, ms);
        ToriRSServer_VarbitSetBitsOn(srv, player, date_vars, 0xfc00u, seconds << 10);
    }
    if( map_clock >= 0 )
        ToriRSServer_WorldSetVarpOn(srv, player, map_clock, srv->tick);
}

/** 5. The player: delays, resumes, queues, timers, then interaction. */
static void
phase_player(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    int bd_on = tick_bd_on();
    uint64_t bd_t = bd_on ? tick_bd_now_us() : 0;
    int delayed;
    int interacted_pre_move;
    int temp_run;

    ToriRSServer_WorldSetActive(srv, player);
    player_clock_vars(srv, player);

    /* Order matches the reference exactly, and it matters: a script resumed
     * here must not have a queue entry started on top of it in the same tick. */
    ToriRSServer_ScriptsResumePlayer(srv);
    ToriRSServer_ScriptsProcessQueues(srv);
    ToriRSServer_ScriptsProcessTimers(srv);
    /* The engine queue is drained *after* the timers, which is where
     * `World.processPlayers` puts `processEngineQueue()`. It holds the zone
     * family, detected in phase 10 of the previous tick — so a zone script runs
     * one tick after the crossing, before this tick's movement rather than
     * after it. */
    ToriRSServer_ScriptsProcessEngineQueue(srv);
    /* A hit since the last turn closes the chat box, after the queues (a box
     * a queue opened on the hit's tick is shut on it: index 4517 [3992]) and
     * before the interaction (the swing it held runs on the same tick: index
     * 4555 [3387]). */
    if( player->hit_closes_chat )
    {
        player->hit_closes_chat = 0;
        interaction_close_chat_behind(srv);
    }
    ToriRSServer_BusyUpdate(srv, player);
    PP_MARK(bd_on, bd_t, PP_SCRIPTS);

    /*
     * Face the interaction / combat target before approach can return early
     * and before tryInteract can clear it — LostCity PathingEntity.setFaceEntity
     * in processPlayers, before processInteraction.
     *
     * Above the action-lock gate, and unconditional, because this is the only
     * writer of the latch: `ToriRSServer_CombatStopPlayerAt` no longer clears it
     * (see the comment there), so a turn this call is skipped on is a turn the
     * release cannot be derived. A locked or dying player is precisely the case
     * that would keep staring at whatever it was fighting. LostCity calls it
     * for every player each turn with no `delayed` gate for the same reason.
     *
     * The one release it defers is a latch set when a click was resolved on
     * the spot by `ToriRSServer_WorldProcessInteraction` (`face_entity_held`; a
     * selftest's drive -- packet handlers no longer resolve): that interaction
     * is already gone, and releasing here would ship only the release.
     */
    if( !player->face_entity_held || ToriRSServer_PlayerFaceEntityWanted(player) >= 0 )
    {
        int const was = player->face_entity;

        ToriRSServer_PlayerSetFaceEntity(player);
        if( was >= 0 && player->face_entity == -1 )
            player_face_release(srv, player, was);
    }
    player->face_entity_held = 0;
    PP_MARK(bd_on, bd_t, PP_FACE);

    /*
     * An action lock is deliberately below every script/queue/timer phase.
     * That placement is its contract: a queued projectile hit still executes,
     * and a queued player_unlock can release the player for this same turn.
     * What stays below the gate is exclusively actor-driven pathing and
     * interaction. A queued script which tried to arm either while the lock
     * remains set is cancelled here rather than resuming after the time-stop.
     */
    if( player->action_locked )
    {
        if( player_has_waypoints(player) || player->dest_x >= 0 ||
            player->dest_z >= 0 || player->combat_target >= 0 ||
            player->interaction.kind != TORIRSSERVER_INTERACT_NONE ||
            player->face_entity != -1 || player->face_target_x != -1 )
            player_cancel_locked_actions(player);
        advance_player(srv);
        run_energy_tick(srv, 0);
        ToriRSServer_CombatPlayerTick(srv);
        PP_MARK(bd_on, bd_t, PP_LOCKED);
        return;
    }

    /*
     * A stun sits below the script phases for the same reason the action lock
     * does — a queued projectile still lands, a queued heal still heals — and
     * above pathing and interaction, which are exactly what it takes away.
     *
     * Unlike the lock this does not return early: combat still ticks, so a
     * stunned player is still a target being hit, and the tick's ordinary
     * bookkeeping below still runs. What it skips is the approach and the
     * interaction, and `advance_player` walks nowhere because the interrupt
     * cleared the route and the inbound gate refuses new ones.
     */
    if( player->stun_ticks > 0 )
    {
        ToriRSServer_WorldStunInterrupt(player);
        advance_player(srv);
        run_energy_tick(srv, 0);
        ToriRSServer_CombatPlayerTick(srv);
        player->stun_ticks--;
        PP_MARK(bd_on, bd_t, PP_LOCKED);
        return;
    }

    /*
     * LostCity Player.processInteraction: tryInteract → pathToPathingTarget →
     * updateMovement → tryInteract. Pre-move try catches a mover that stepped
     * adjacent this tick before a stale walk carries the player past them;
     * last-waypoint full repath aims the step at where they are now.
     */
    /*
     * Both tries are gated on the delayed half of `canAccess()`
     * (Player.ts:1257 and :1289): an interaction latched before a queue or a
     * timer p_delayed the player waits the delay out -- still walking -- and
     * fires once it is over. Without the gate the npc's [opnpc1] started on
     * top of the parked script and the one-parked-script rule dropped
     * whichever suspended second, dialogue page and all. The post-move
     * give-up is inside the same gate in the reference, so a delayed player
     * standing still does not lose the target to "I can't reach that!".
     * (The modal half of canAccess is not ported here.)
     */
    delayed = player_delayed(srv, player);
    /* A target inside a halted zone is waited for exactly like a delay. */
    if( interaction_target_debug_hidden(srv) )
        delayed = 1;
    interacted_pre_move = 0;
    if( player->interaction.kind != TORIRSSERVER_INTERACT_NONE )
    {
        if( !delayed && interaction_try(srv, 0) )
            interacted_pre_move = 1;
        else
            interaction_path_to_pathing_target(srv);
    }
    PP_MARK(bd_on, bd_t, PP_INTERACT_PRE);

    /* advance_player fires an armed walktrigger immediately before each
     * concrete tile. That preserves the ordinary freeze/stun veto and also
     * gives controller-style content both tiles of a running tick. */
    temp_run = player->temp_run;
    advance_player(srv);
    /* A tick whose interaction fired before movement is one on which the
     * reference never reaches updateMovement (Player.ts processInteraction:
     * the `if (!interacted)` block holds it), so the `p_temprun` that
     * interaction's script just set is not cleared by this tick's empty route
     * -- it is the next tick's p_walk it was set for (a sled ride's
     * p_teleport; p_temprun; p_delay(0); p_walk). */
    if( interacted_pre_move )
        player->temp_run = temp_run;
    PP_MARK(bd_on, bd_t, PP_ADVANCE);
    player_process_locstep(srv);

    if( !delayed && player->interaction.kind != TORIRSSERVER_INTERACT_NONE )
    {
        if( !interaction_try(srv, player->steps_taken == 0) )
            interaction_continue_or_give_up(srv);
    }
    PP_MARK(bd_on, bd_t, PP_INTERACT_POST);
    /* After movement: face a loc/obj target if we walked over and held still
     * (LostCity reorient(); needs this-tick steps_taken). The face_target
     * stash survives interaction_clear, so FACE_COORD ships on the same tick
     * the op fires. */
    player_reorient(player);
    /* Energy is spent on the steps that were actually taken, so a route that
     * ran out of tiles this tick regenerates instead of draining. */
    run_energy_tick(srv, player->running ? player->move_count : 0);
    /* Energy that ran out this tick darkened the orb AFTER the step was
     * taken: the speed changes in this update, not the next. Jagex sends the
     * two-tile step with `move_speed=walk` and `temp_move_speed=run` on the
     * tick the bar empties (RSProx index 651, rev 229: 4/4 at [87] [97] [150]
     * [277], varp 173 1->0 and energy=0 the same tick); the encoder adds the
     * temp itself, since the step (2) now differs from the speed sent (1). */
    player_move_speed_sync(player);
    /* Before the swing: a prayer that ran out this tick must not protect the
     * hit that lands on it. */
    ToriRSServer_CombatPlayerTick(srv);
    /* After the swing, so the bar shows the hitpoints this tick left behind
     * rather than the ones it started with. */
    ToriRSServer_HpBarTick(srv, player);
    /* Beside it, and for the same reason: the helper panel reports on what the
     * player is doing, so it reads the tick's outcome rather than its input. */
    ToriRSServer_HelperTick(srv, player);
    PP_MARK(bd_on, bd_t, PP_TAIL);
}

/*
 * `busy` (varbit 12393, rev 237+): what the server's own busy test says --
 * LostCity's Player.busy(), delayed OR a modal open -- sent whenever it moves
 * (RSProx, the Colosseum's rev 237/238 sessions: busy=1 on 18,363 of 18,388
 * ticks a main, side or chat modal was up, 0 on 189,895 of 190,285 without).
 * A modal in toplevel_display's displaymodal counts too: the welcome screen
 * (index 4731, 4735: 1 from the login burst to Play) and the fullscreen world
 * map's floater_blankmodal (4737 [14] -> [18], [21] -> [23], the phone's 4398
 * [44] -> [73]); the floating map, an overlay, does not (4737 [25]).
 *
 * It is sampled once a turn, after the resumed scripts, queues and timers and
 * before the interaction: a modal an input or a queue opened (the cards at a
 * wave's end, 384/384) or closed (a button, 526) shows the same tick, one an op
 * opened the next (Minimus 180/186, the chest 66/66, a bank 84/84).
 *
 * Content can hold it too (`busy_hold`): a chain of queues the recordings show
 * as one delayed script (Sol's opening) writes `%varbit_busy` itself.
 */
int
ToriRSServer_BusyVarbit(void)
{
    static int id = -2;

    if( id == -2 )
        id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT, "varbit_busy");
    return id;
}

static int
busy_now(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player)
{
    return player->busy_hold || player_delayed(srv, player) || player->mainmodal_group > 0 ||
           player->sidemodal_group > 0 || player->chatmodal_group > 0 || player->displaymodal_group > 0;
}

void
ToriRSServer_BusyUpdate(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    int const id = ToriRSServer_BusyVarbit();
    int const busy = busy_now(srv, player);

    if( id >= 0 && ToriRSServer_VarbitGet(player, id) != busy )
        ToriRSServer_VarbitSetOn(srv, player, id, busy);
}

int
ToriRSServer_BusyHold(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int value)
{
    int const id = ToriRSServer_BusyVarbit();

    assert(id >= 0);
    player->busy_hold = value != 0;
    return ToriRSServer_VarbitSetOn(srv, player, id, busy_now(srv, player));
}

static void
phase_players(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;

    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        if( player->login_scene_pending || player->rebuild_scene_pending )
            continue;
        /* Halted by the script debugger: no queue, timer, interaction, move or
         * swing. Its client is still sent every frame (phase_clients_out),
         * which with nothing changing reads as standing idle. */
        if( TORIRSSERVER_DEBUG_HALTED(srv, player->x, player->z, player->level) )
        {
            ToriRSServer_DebugFreezePlayer(srv, player);
            continue;
        }
        phase_player(player);
    }
}

/*
 * A clock from the environment (a test's short one), 0 when unset.
 * test-torirsserver-host-reattach waits 20 ticks for a dropped connection, not
 * five minutes.
 */
static int32_t
logout_clock_from_env(const char* env)
{
    const char* configured = getenv(env);

    return configured && atoi(configured) > 0 ? (int32_t)atoi(configured) : 0;
}

/* One `[logout]` key's value as ticks; a value that is not a positive number
 * stops the boot, naming the file. */
static int32_t
logout_clock_parse(
    const char* path,
    const char* key,
    const char* value)
{
    char* end = NULL;
    long ticks = strtol(value, &end, 10);

    while( end && (*end == ' ' || *end == '\t') )
        end++;
    if( !end || end == value || (*end != '\0' && *end != ';') || ticks <= 0 || ticks > INT32_MAX )
    {
        fprintf(stderr, "torirsserver: %s [logout] %s=%s is not a tick count\n", path, key, value);
        abort();
    }
    return (int32_t)ticks;
}

/*
 * `[logout]` no_connection_ticks= / no_response_ticks= from the revconfig cache
 * INI at `path`. Leaves *out untouched for a key the file does not state; 0 when
 * there is no such file.
 */
static int
logout_clocks_read(
    const char* path,
    int32_t* no_connection,
    int32_t* no_response)
{
    FILE* file = fopen(path, "rb");
    struct INIReader reader;
    struct INIElement element;
    uint8_t* data;
    long size;
    int in_section = 0;

    if( !file )
        return 0;
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    assert(size >= 0);
    data = ToriMem_Calloc(ToriMem_ServerWorld(), (size_t)size + 1, 1);
    assert(data);
    if( fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        fprintf(stderr, "torirsserver: could not read %s\n", path);
        abort();
    }
    fclose(file);
    ini_reader_init(&reader);
    for( ;; )
    {
        int status = ini_reader_next(&reader, data, (uint32_t)size, &element);

        if( status != TORI_INI_ERR_OK )
        {
            if( status != TORI_INI_ERR_NONE )
            {
                fprintf(stderr, "torirsserver: %s does not parse (%d)\n", path, status);
                abort();
            }
            break;
        }
        if( element.kind == INI_ELEMENT_SECTION )
        {
            in_section = strcmp(element._section.name, "logout") == 0;
            continue;
        }
        if( element.kind != INI_ELEMENT_KEYVAL || !in_section )
            continue;
        if( strcmp(element._keyval.name, "no_connection_ticks") == 0 )
            *no_connection = logout_clock_parse(path, element._keyval.name, element._keyval.value);
        else if( strcmp(element._keyval.name, "no_response_ticks") == 0 )
            *no_response = logout_clock_parse(path, element._keyval.name, element._keyval.value);
        else
        {
            fprintf(stderr, "torirsserver: %s [logout] has no key '%s'\n", path, element._keyval.name);
            abort();
        }
    }
    ToriMem_Free(ToriMem_ServerWorld(), data);
    return 1;
}

void
ToriRSServer_LogoutClocksLoad(struct ToriRSServer* srv)
{
    char fallback_path[256];
    const char* path = getenv("TORIRSSERVER_REVCONFIG");
    const struct ToriRSServerRevconfig* rc = ToriRSServer_Revconfig();
    int32_t no_connection = 0;
    int32_t no_response = 0;
    int32_t env_connection;
    int32_t env_response;
    int found;

    assert(srv);
    assert(srv->wire);
    assert(srv->wire->name);
    if( srv->logout_no_connection_ticks > 0 )
        return;
    if( !path || !path[0] )
    {
        snprintf(fallback_path, sizeof(fallback_path), "revconfig/%s/client_revconfig_%s.ini",
                 srv->wire->name, srv->wire->name);
        path = fallback_path;
    }
    found = logout_clocks_read(path, &no_connection, &no_response);
    if( rc )
    {
        /* The server revconfig's [logout] beats the client revconfig's, key
         * by key; each clock's source is said once per process. */
        static int said;
        int32_t const old_connection = no_connection;
        int32_t const old_response = no_response;

        if( rc->no_connection_ticks > 0 )
            no_connection = rc->no_connection_ticks;
        if( rc->no_response_ticks > 0 )
            no_response = rc->no_response_ticks;
        if( !said )
        {
            said = 1;
            fprintf(stderr,
                    "torirsserver: logout clocks: no connection %d ticks (%s), no response %d "
                    "ticks (%s)\n",
                    no_connection > 0 ? no_connection : TORIRSSERVER_TIMEOUT_NO_CONNECTION_TICKS,
                    rc->no_connection_ticks > 0 ? rc->path
                    : no_connection > 0         ? path
                                                : "reference",
                    no_response > 0 ? no_response : TORIRSSERVER_TIMEOUT_NO_RESPONSE_TICKS,
                    rc->no_response_ticks > 0 ? rc->path
                    : no_response > 0         ? path
                                              : "reference");
            if( (rc->no_connection_ticks > 0 && old_connection > 0) ||
                (rc->no_response_ticks > 0 && old_response > 0) )
                fprintf(stderr,
                        "torirsserver:   %s [logout] also states %s%s%s (%d, %d); the server "
                        "revconfig's are used\n",
                        path, rc->no_connection_ticks > 0 && old_connection > 0 ? "no_connection_ticks" : "",
                        rc->no_connection_ticks > 0 && old_connection > 0 &&
                                rc->no_response_ticks > 0 && old_response > 0
                            ? " and "
                            : "",
                        rc->no_response_ticks > 0 && old_response > 0 ? "no_response_ticks" : "",
                        old_connection, old_response);
        }
    }
    else
        fprintf(stderr,
                "torirsserver: logout clocks: no connection %d ticks%s, no response %d ticks%s (%s%s)\n",
                no_connection > 0 ? no_connection : TORIRSSERVER_TIMEOUT_NO_CONNECTION_TICKS,
                no_connection > 0 ? "" : " [reference]",
                no_response > 0 ? no_response : TORIRSSERVER_TIMEOUT_NO_RESPONSE_TICKS,
                no_response > 0 ? "" : " [reference]",
                path,
                !found ? ": no such file" : no_connection > 0 || no_response > 0 ? " [logout]" : " has no [logout]");
    if( no_connection <= 0 )
        no_connection = TORIRSSERVER_TIMEOUT_NO_CONNECTION_TICKS;
    if( no_response <= 0 )
        no_response = TORIRSSERVER_TIMEOUT_NO_RESPONSE_TICKS;
    env_connection = logout_clock_from_env("TORIRSSERVER_TIMEOUT_NO_CONNECTION_TICKS");
    env_response = logout_clock_from_env("TORIRSSERVER_TIMEOUT_NO_RESPONSE_TICKS");
    if( env_connection > 0 || env_response > 0 )
        fprintf(stderr, "torirsserver: logout clocks from the environment:%s%s\n",
                env_connection > 0 ? " TORIRSSERVER_TIMEOUT_NO_CONNECTION_TICKS" : "",
                env_response > 0 ? " TORIRSSERVER_TIMEOUT_NO_RESPONSE_TICKS" : "");
    srv->logout_no_connection_ticks = env_connection > 0 ? env_connection : no_connection;
    srv->logout_no_response_ticks = env_response > 0 ? env_response : no_response;
}

/*
 * The six-hour session's warnings (TORIRSSERVER_SESSION_LIMIT_TICKS): ticks
 * 33000, 35000 and 35500 of it, exact in every recorded session.
 */
static void
session_limit_warn(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    static const struct
    {
        int32_t before;
        int minutes;
    } k_warnings[] = { { 3000, 30 }, { 1000, 10 }, { 500, 5 } };
    int32_t age;

    if( player->session_start_tick == TORIRSSERVER_INPUT_TICK_NEVER )
        return;
    age = (int32_t)srv->tick - player->session_start_tick;
    for( size_t i = 0; i < sizeof(k_warnings) / sizeof(k_warnings[0]); i++ )
    {
        char line[160];

        if( age != TORIRSSERVER_SESSION_LIMIT_TICKS - k_warnings[i].before )
            continue;
        snprintf(line, sizeof(line),
                 "<col=7f007f>You will be logged out in approximately %d minutes. Make sure you "
                 "move to a safe area or log out now.",
                 k_warnings[i].minutes);
        ToriRSServer_SendMessage(player, line);
    }
    if( age >= TORIRSSERVER_SESSION_LIMIT_TICKS )
    {
        player->request_idle_logout = 1;
        player->logout_reason = TORIRSSERVER_LOGOUT_KICKED;
    }
}

/**
 * 6. Logouts: LostCity's World.processLogouts, after every player has run.
 *
 * Who asks:
 * - the button's `p_logout` (`requestLogout`), told why once when a hold refuses it;
 * - the client's IDLE and the six-hour limit (`requestIdleLogout`, told `kicked`);
 * - `srv->logout_no_connection_ticks` with no connection (`requestIdleLogout`);
 * and who is forced, past any `p_preventlogout`: everyone on a shutdown (told
 * `updating`), and a player the world has heard nothing from for
 * `srv->logout_no_response_ticks` (both from the revconfig's [logout]:
 * ToriRSServer_LogoutClocksLoad).
 *
 * A request nothing holds, or a force, makes the player `logging_out`. A player
 * logging out is no longer valid (ToriRSServer_PlayerIsValid), and leaves once it
 * can be accessed, its engine queue is empty and every queued script left is a
 * `^discard` long queue; until then it waits, its modal closed each tick, its
 * timers stopped and its `^accelerate` long queues due.
 *
 * Leaving is the client told (LOGOUT_WITHREASON) and the session ended: the host
 * flushes that last packet, and its teardown removes the player, which is where
 * `[logout]` runs (ToriRSServer_WorldRemovePlayer; the reference runs it here,
 * then removePlayer). A player standing in the world with no connection is
 * removed by the host after this tick. A scriptrun bot has neither clock: it is
 * told, through the packet sink, and stays.
 */
static void
phase_logouts(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;
    int32_t const tick = (int32_t)srv->tick;

    assert(srv->logout_no_connection_ticks > 0);
    assert(srv->logout_no_response_ticks > 0);
    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        int discardable = 1;
        int force = 0;

        if( player->logout_requested )
            continue;
        ToriRSServer_WorldSetActive(srv, player);
        if( player->session )
            player->last_connected_tick = tick;
        session_limit_warn(srv, player);
        if( srv->shutting_down ||
            (player->last_response_tick != TORIRSSERVER_INPUT_TICK_NEVER &&
             tick - player->last_response_tick >= srv->logout_no_response_ticks) )
        {
            /* World shutdown, or x-logged / heard nothing from: forced. */
            player->logging_out = 1;
            force = 1;
            if( srv->shutting_down )
                player->logout_reason = TORIRSSERVER_LOGOUT_UPDATING;
        }
        else if( player->last_connected_tick != TORIRSSERVER_INPUT_TICK_NEVER &&
                 tick - player->last_connected_tick >= srv->logout_no_connection_ticks )
            /* Connection lost: an idle logout, which a hold defers. */
            player->request_idle_logout = 1;

        if( player->request_logout || player->request_idle_logout )
        {
            if( tick >= player->prevent_logout_until )
            {
                /* The button's answer is `requested`, whatever else asked. */
                if( player->request_logout && !player->logging_out )
                    player->logout_reason = TORIRSSERVER_LOGOUT_REQUESTED;
                player->logging_out = 1;
            }
            else if( player->request_logout && player->prevent_logout_message_set )
            {
                /* Chat type 4, ENGINE: Jagex's refusal lines are all this kind
                 * (RSProx: "You can't log out until 10 seconds after the end of
                 * combat.", "You cannot logout at the start of a wave!", "You need
                 * to wait a few moments before you can log out." -- every one
                 * `type=engine`), never a game message. */
                ToriRSServer_SendMessageTyped(player, 4, player->prevent_logout_message);
                player->prevent_logout_message_set = 0;
            }
            player->request_logout = 0;
            player->request_idle_logout = 0;
        }
        if( !player->logging_out || (!force && tick < player->prevent_logout_until) )
            continue;

        ToriRSServer_WorldCloseModal(srv);
        for( int i = 0; i < TORIRSSERVER_QUEUE_MAX; i++ )
        {
            const struct ToriRSServerQueued* entry = &player->queue[i];

            /* The reference's `queue` list: weak entries live apart from it
             * (and the modal close just discarded them). */
            if( !entry->active || entry->kind == TORIRSSERVER_QUEUE_WEAK )
                continue;
            if( entry->kind == TORIRSSERVER_QUEUE_LONG && entry->logout_action == 1 )
                continue;
            discardable = 0;
            break;
        }
        for( int i = 0; i < TORIRSSERVER_ENGINE_QUEUE_MAX && discardable; i++ )
            if( player->engine_queue[i].active )
                discardable = 0;
        if( player->quest_pending_count > 0 )
            discardable = 0;
        if( !discardable || !ToriRSServer_PlayerCanAccess(srv, player) )
            continue;

        player->logout_requested = 1;
        world_run_logout_trigger(srv, player);
        ToriRSServer_SendLogout(player, (enum ToriRSServerLogoutReason)player->logout_reason);
        if( player->session )
            ToriRSServer_SessionKill(player->session);
    }
}

/** 7. Logins, which run the [login] trigger. */
static void
phase_logins(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;

    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        if( !player->login_pending )
            continue;
        player->login_pending = 0;
        ToriRSServer_WorldSetActive(srv, player);
        /* The C burst already sent the scene, the gameframe and the containers —
         * that is engine work. [login] is where anything an operator would want
         * to change without recompiling belongs.
         *
         * Specific, not the chain: `[login]` has no subject, so the reference
         * asks for the global form directly (`Player.ts` getByTriggerSpecific)
         * rather than walking two rungs that cannot exist. */
        ToriRSServer_ScriptsRunTriggerSpecific(srv, SS_TRIGGER_LOGIN, -1, -1, -1);
    }
}

/** 8. Loc/obj respawn timers and the zone bookkeeping. */
/*
 * Every runtime loc mutation in the world goes through here.
 *
 * Three things have to happen together and used to happen in three places: the
 * scene's collision has to move, the ZoneMap has to record that this tile no
 * longer matches the map square, and the zone has to queue the wire event. The
 * old shape did only the third — `ToriRSServer_WorldBroadcastLoc` walked the player
 * pool and sent LOC_ADD_CHANGE to everyone on that level whose scene contained
 * the tile — which is correct for whoever is standing there and silently wrong
 * for everyone else forever, because a broadcast has no memory.
 *
 * The key is `(x, z, level, shape)`, which is what the wire uses: LOC_ADD_CHANGE
 * and LOC_DEL identify a loc by its tile and its shape, and a tile can hold a
 * wall and a piece of scenery at once.
 */
int
ToriRSServer_WorldLocSet(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape,
    int loc_id,
    int angle,
    enum ToriRSServerLocSetKind kind)
{
    struct ToriRSServerLocOps ops;

    ToriRSServer_LocOpsDefault(&ops);
    return ToriRSServer_WorldLocSetOps(srv, x, z, level, shape, loc_id, angle, kind, &ops);
}

/* The body of ToriRSServer_WorldLocSetOps, already bound to the window the
 * mutation lands in (`covered` says whether the tile's map square is loaded in
 * the collision store). */
static int
world_loc_set_ops_in_window(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape,
    int loc_id,
    int angle,
    enum ToriRSServerLocSetKind kind,
    const struct ToriRSServerLocOps* ops,
    int covered)
{
    int slot = ToriRSServer_SceneFindLocExact(x, z, level, shape);
    struct ToriRSServerSceneLoc* existing = ToriRSServer_SceneLoc(slot);
    /*
     * What the cache says is here, captured before the scene is touched and
     * only used when the ZoneMap has no record yet — a second change would ask
     * the scene and get our own first edit back. -1 for a tile the map square
     * has nothing on, which is how a `loc_add` is told from a `loc_change`.
     */
    struct ToriRSServerZoneLoc* known = ToriRSServer_ZoneLocFind(srv, x, z, level, shape);
    int base_id = known ? known->base_loc_id : (existing ? existing->loc_id : -1);
    int base_angle = known ? known->base_angle : (existing ? existing->angle : 0);
    /* Read before anything touches the scene: `ToriRSServer_SceneAddLoc` can grow
     * the loc array, and `existing` points into it. */
    int existing_active = existing && existing->active;
    int existing_angle = existing ? existing->angle : angle;
    int over_base = 0;

    assert(ops);

    /*
     * A tile whose map square is not loaded. The reference has no such case —
     * its World holds every zone — and content is entitled to the same reach:
     * puro-puro's crop circle rotates through eight farms and at most one of
     * them is ever near a player. The ZoneMap is world-indexed and is the
     * durable authority anyway (§3.17), so the mutation is recorded there and
     * the scene halves (collision, the slot array) are skipped; the rebuild's
     * `ToriRSServer_WorldLocsReapply` puts the record onto a window if one is
     * ever built over it.
     *
     * What this cannot know is the map square's own loc on that tile: `base`
     * stays -1 unless an earlier in-scene change captured it, so an
     * out-of-scene add onto a tile whose square already holds a same-shape
     * static loc records "nothing was here" and a later revert removes rather
     * than restores. Reading the square from the cache on this path would fix
     * that; nothing needs it yet.
     */
    if( !covered )
    {
        if( loc_id < 0 )
        {
            /* Deleting what nothing recorded: out here the ZoneMap is the only
             * memory, so an unknown tile is a caller bug, same as an in-scene
             * delete of an empty tile. */
            if( !known )
                return 0;
            angle = known->angle;
        }
        else if( ToriRSServer_LocInfoCount() > 0 && !ToriRSServer_LocKnown(loc_id) )
        {
            return 0;
        }
        /* No scene out here, so nothing is standing underneath to preserve —
         * `base_id` stays -1 unless an earlier in-scene change captured it. */
        ToriRSServer_ZoneLocChanged(srv, x, z, level, shape, loc_id, angle, base_id, base_angle,
                                 0, ops);
        /* "Covered" is judged against the BOUND window only, and the bound
         * window at mutation time is whoever is acting — content furnishing
         * a vessel deck acts from a player whose window sits under the hull,
         * thousands of tiles from the deck instance. The deck's OWN pinned
         * window covers the tile and is already built, so the mutation must
         * land there too or `ToriRSServer_SceneFindLoc` (the OPLOC handler's
         * lookup, which reads the bound window's slot array) never finds
         * what every client is drawing. The mirror binds each covering
         * window, applies, and restores the binding. */
        return 1;
    }

    if( loc_id < 0 )
    {
        struct ToriRSServerSceneLoc* revealed;

        if( !existing || !ToriRSServer_SceneRemoveLoc(slot) )
            return 0;
        /* The removed loc's own angle, not the caller's: LOC_DEL carries
         * shape+angle and the client matches on both. */
        angle = existing_angle;

        /*
         * Removing a `loc_add`ed loc uncovers the map square's own loc, which
         * was never removed (ToriRSServer_SceneAddLoc). The tile is not empty, so
         * the clients must not be told it is: send that loc instead, which is
         * also what retires the ZoneMap record, because a tile back to what the
         * cache says has nothing left to replay.
         */
        revealed = ToriRSServer_SceneLoc(ToriRSServer_SceneFindLocExact(x, z, level, shape));
        if( revealed && revealed->active )
        {
            /* The uncovered loc's own menu, not the caller's: this is the map
             * square's loc reappearing, and what it offers is what its loctype
             * offers. Passing the removal's `ops` here would leave a closed
             * door wearing the open one's "Close". */
            ToriRSServer_ZoneLocChanged(srv, x, z, level, shape, revealed->loc_id,
                                     revealed->angle, base_id, base_angle, 0,
                                     &revealed->ops);
            return 1;
        }
    }
    else if( kind == TORIRSSERVER_LOC_SET_ADD )
    {
        int added = ToriRSServer_SceneAddLoc(x, z, level, loc_id, shape, angle);

        if( added < 0 )
            return 0;
        ToriRSServer_SceneLocSetOps(added, ops);
        over_base = existing_active;
    }
    else if( existing )
    {
        if( !ToriRSServer_SceneReplaceLoc(slot, loc_id, angle) )
            return 0;
        ToriRSServer_SceneLocSetOps(slot, ops);
    }
    else
    {
        int added = ToriRSServer_SceneAddLoc(x, z, level, loc_id, shape, angle);

        if( added < 0 )
            return 0;
        ToriRSServer_SceneLocSetOps(added, ops);
    }

    ToriRSServer_ZoneLocChanged(srv, x, z, level, shape, loc_id, angle, base_id, base_angle,
                             over_base, ops);
    return 1;
}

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
    const struct ToriRSServerLocOps* ops)
{
    /* The mutation lands in a window that actually covers the tile — the bound
     * one when it does (the acting player's own scene), else any built window
     * that does — and world_loc_mirror then repeats it into the rest. The
     * caller's binding is restored on every path: a script that mutates a loc
     * across the world must not leave the engine bound to a stranger's
     * window. */
    struct ToriRSServerSceneWindow* home = ToriRSServer_SceneBoundWindow();
    struct ToriRSServerSceneWindow* covering = ToriRSServer_SceneWindowFind(x, z);
    int result;

    if( covering )
        ToriRSServer_SceneBindWindow(covering);
    /*
     * The store, not a window's view, decides where the change lands. A window
     * holds a ring of squares beyond its 104x104 view, and a square nobody
     * holds lingers before it is dropped; in both cases the square is loaded
     * and is what the next lookup reads, though no view contains the tile. A
     * change applied only to the ZoneMap there left the square describing the
     * old loc: a door whose 500-tick revert fired while its player was away
     * came back shut on every client and open in the store, and the next Open
     * found no loc on the tile (imp, '<- OPLOC1 23972 at 3109,3167 slot=-1').
     * A square that is not loaded is rebuilt from the cache and the ZoneMap
     * when it loads, so the ZoneMap alone is right only for that one.
     */
    result = world_loc_set_ops_in_window(srv, x, z, level, shape, loc_id, angle, kind, ops,
                                         ToriRSServer_SceneContains(x, z));
    ToriRSServer_SceneBindWindow(home);
    if( result )
        ToriRSServer_TicklogLocSet(srv, ToriRSServer_CoordPack(level, x, z), loc_id, shape, angle,
                                   (int)kind);
    return result;
}

/** One recorded change, put back onto the collision store, which builds squares
 *  from the cache alone. `user` is the square that just loaded (a
 *  WorldTileBox), or NULL for every loaded square. A record whose square is
 *  not loaded is left alone: it stays in the ZoneMap and re-applies when the
 *  square loads. */
static void
reapply_loc(
    struct ToriRSServerZoneLoc* loc,
    void* user)
{
    const struct WorldTileBox* box = (const struct WorldTileBox*)user;
    int slot;

    if( box && (loc->x < box->x0 || loc->x > box->x1 || loc->z < box->z0 || loc->z > box->z1) )
        return;
    if( !ToriRSServer_SceneContains(loc->x, loc->z) )
        return;
    slot = ToriRSServer_SceneFindLocExact(loc->x, loc->z, loc->level, loc->shape);
    if( loc->loc_id < 0 )
    {
        ToriRSServer_SceneRemoveLoc(slot);
        return;
    }
    /* `over_base` replays a `loc_add` as an add — the map square's own loc has
     * to keep standing underneath, or removing this one again leaves the tile
     * empty and the wall a door swung past never comes back. */
    if( loc->over_base || !ToriRSServer_SceneLoc(slot) )
        slot = ToriRSServer_SceneAddLoc(loc->x, loc->z, loc->level, loc->loc_id, loc->shape,
                                     loc->angle);
    else if( !ToriRSServer_SceneReplaceLoc(slot, loc->loc_id, loc->angle) )
        return;
    if( slot < 0 )
        return;
    /* The rebuild re-read the scene from the cache, so the slot is back to its
     * loctype's menu; the ZoneMap record is where the placement's own survived.
     * Without this the first scene rebuild after a door opened would leave it
     * drawn open and offering "Open" again. */
    ToriRSServer_SceneLocSetOps(slot, &loc->ops);
}


void
ToriRSServer_WorldLocsReapply(struct ToriRSServer* srv)
{
    /* One store: the replay is idempotent (a delete on an already-deleted
     * slot is a no-op, a change re-lands the same id), so a square that
     * already carries a record just keeps it. */
    ToriRSServer_ZoneLocsForeach(srv, reapply_loc, NULL);
}

/*
 * Put a loc mutation back when its timer runs out.
 *
 * `loc_change`, `loc_del` and `loc_add` all carry a duration, and reverting is
 * what makes a skilling loop a loop: a tree becomes a stump for N ticks and
 * then is a tree again. The reference reverts in the zone phase and so does
 * this, which matters for ordering — a script suspended in phase 5 cannot see
 * a revert that has not happened yet, and a revert cannot land after the
 * encoders in phase 10 have already described the zone.
 *
 * A duration of 0 means "forever": the reference treats it as no timer at all,
 * which is what a quest permanently opening a wall wants.
 */
void
ToriRSServer_WorldLocReverts(struct ToriRSServer* srv)
{
    for( int i = 0; i < TORIRSSERVER_LOC_REVERT_MAX; i++ )
    {
        struct ToriRSServerLocRevert* entry = &srv->loc_reverts[i];

        if( !entry->active )
            continue;
        /* In a zone the script debugger halted the countdown waits with
         * everything else there: a stump stays a stump, an arrow stays in
         * the air. */
        if( TORIRSSERVER_DEBUG_HALTED(srv, entry->x, entry->z, entry->level) )
            continue;
        if( --entry->delay > 0 )
            continue;
        entry->active = 0;

        /*
         * One call for both directions. `loc_id < 0` undoes a `loc_add`, and
         * anything else puts a loc back whether the tile is currently empty
         * (a `loc_del` expiring) or holding the changed form (a `loc_change`
         * expiring) — `ToriRSServer_WorldLocSet` decides which by looking, rather
         * than by remembering which opcode armed the timer.
         *
         * Whether anyone is watching does not matter. A revert aimed at a
         * tile whose square is loaded lands in the store whether or not a
         * window's view holds it, and one whose square is not loaded is
         * recorded in the ZoneMap, which the square replays when it loads: a
         * loc change with no observer still happened. What can refuse is the
         * change itself (an unknown loc id, a delete of nothing), and that is
         * reported rather than swallowed.
         */
        /*
         * Undoing a `loc_add` takes away the loc that was added, and never the
         * map square's own.
         *
         * The two can end up looking alike. `loc_add` puts a dynamic loc over an
         * inactive static one and `ToriRSServer_ZoneLocChanged` then *retires* the
         * ZoneMap record, because the tile is back to the id and angle the cache
         * states and there is nothing left to replay — which is right, and which
         * means the next scene rebuild re-reads the square and the dynamic loc is
         * simply gone. The timer this entry armed is not: it fires later against a
         * tile whose only loc is the static one, and removing that deletes a
         * record of the world the cache owns. It does not come back on a rebuild
         * either, because this same call records `loc_id = -1` in the ZoneMap and
         * `ToriRSServer_WorldLocsReapply` faithfully re-deletes it every time.
         *
         * Lumbridge's castle door is where it was found. `[proc,door_open_active]`
         * is `loc_del(500)` + `loc_add(…, 500)` and closing it again is another
         * pair five ticks behind, so 500 ticks after any door in the world is
         * opened and shut the door's own tile is emptied: `ToriRSServer --selftest`'s
         * use-on section, which runs long after the doors section, found
         * `dugupsoil2_grey` where the door should be. A door that is opened and
         * left open is unaffected — its ZoneMap record stands, so the added loc is
         * still there for the timer to find.
         */
        if( entry->loc_id < 0 )
        {
            struct ToriRSServerSceneLoc* standing = ToriRSServer_SceneLoc(ToriRSServer_SceneFindLocExact(
                entry->x, entry->z, entry->level, entry->shape));

            if( standing && standing->active && standing->is_static )
                continue;
        }
        if( !ToriRSServer_WorldLocSet(srv, entry->x, entry->z, entry->level, entry->shape,
                                   entry->loc_id, entry->angle, TORIRSSERVER_LOC_SET_CHANGE) &&
            srv->verbose )
            fprintf(stderr,
                    "torirsserver: a loc revert at %d,%d could not apply; %d stays as it is\n",
                    entry->x, entry->z, entry->loc_id);
    }
}

/*
 * Queue a revert. `duration` of 0 is "never", matching the reference.
 *
 * Returns 0 when the table is full, and the caller's mutation still stands —
 * which is the right failure: a loc that changed and never changes back is a
 * visible bug, where refusing the change outright would make the script look
 * broken instead.
 *
 * A duration that cannot be incremented is "never" as well, and that is not a
 * theoretical case: `^inferno_loc_duration` is `^max_32bit_int`, which is how
 * the Inferno states a permanent mutation. `INT_MAX + 1` below is signed
 * overflow, and once the tree started building optimised by default the
 * wrapped counter read as already-expired — so every seal wall snapped back to
 * its intact form a tick after it changed, the middle slab that had just been
 * deleted came back, and the terminal rubble was removed again the tick after
 * it was placed. The whole Zuk cutscene played against locs that undid
 * themselves. Clamping here rather than in the content keeps any script's
 * "forever" from meaning "next tick".
 */
/*
 * Whether a loc stands on (x, z, level, shape) right now: the collision store
 * when the tile's square is loaded, else the ZoneMap record (the only memory
 * of a tile no loaded square holds).
 */
static int
world_loc_key_live(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape)
{
    struct ToriRSServerZoneLoc* record;

    /* The same test the mutation makes (ToriRSServer_WorldLocSetOps): a
     * loaded square is the truth, whether or not a window's view holds it. */
    if( ToriRSServer_SceneContains(x, z) )
    {
        struct ToriRSServerSceneLoc* standing =
            ToriRSServer_SceneLoc(ToriRSServer_SceneFindLocExact(x, z, level, shape));

        return standing && standing->active;
    }
    record = ToriRSServer_ZoneLocFind(srv, x, z, level, shape);
    return record && record->loc_id >= 0;
}

/*
 * The ticks left on the tile's one pending revert (see the lifecycle note on
 * ToriRSServer_WorldLocRevertQueue below), or 0 when nothing there is timed.
 * `delay` is armed as duration + 1 and drops once a tick before the revert
 * runs, so a loc added for 102 ticks reads 102 in the tick it was added.
 */
int
ToriRSServer_WorldLocLifetime(
    const struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape)
{
    assert(srv);

    for( int i = 0; i < TORIRSSERVER_LOC_REVERT_MAX; i++ )
    {
        const struct ToriRSServerLocRevert* entry = &srv->loc_reverts[i];

        if( !entry->active )
            continue;
        if( entry->x != x || entry->z != z || entry->level != level ||
            entry->shape != shape )
            continue;
        return entry->delay > 1 ? entry->delay - 1 : 0;
    }
    return 0;
}

/*
 * Move the tile's pending revert to `ticks` from now, the inverse of
 * ToriRSServer_WorldLocLifetime. Nothing is sent: the loc standing there does
 * not change. Returns 0 when the tile has no timed loc to move.
 */
int
ToriRSServer_WorldLocSetLifetime(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape,
    int ticks)
{
    assert(srv);
    assert(ticks > 0);

    for( int i = 0; i < TORIRSSERVER_LOC_REVERT_MAX; i++ )
    {
        struct ToriRSServerLocRevert* entry = &srv->loc_reverts[i];

        if( !entry->active )
            continue;
        if( entry->x != x || entry->z != z || entry->level != level ||
            entry->shape != shape )
            continue;
        entry->delay = ticks + 1;
        return 1;
    }
    return 0;
}

int
ToriRSServer_WorldLocRevertQueue(
    struct ToriRSServer* srv,
    int duration,
    int loc_id,
    int shape,
    int angle,
    int x,
    int z,
    int level)
{
    int forever = duration <= 0 || duration >= INT_MAX;

    /*
     * RE-STATING a tile's revert restarts the pending one's CLOCK; it does not
     * add a second, and it does not change what the revert puts back. Two
     * reverts for one tile is not a state the world can be in — whichever
     * fires first undoes the loc, and the other then undoes whatever happens
     * to be standing there when it lands.
     *
     * The clock: the Maiden's blood trails. A blood spawn that walks back over
     * its own trail re-covers the tile, and the reference restarts the clock:
     * Zenyte's `BloodTrail.resetTimer()` sets `ticks = 30` again, which is what
     * produces the runs of 40, 50, 60, 90 and 110 ticks in the recorded raids
     * (docs/TOB_RESEARCH.md M5). Queueing a second revert instead left the
     * FIRST one standing, so a re-covered tile expired 30 ticks after it was
     * first painted however many times it was refreshed.
     *
     * The target: LostCity gives a loc ONE lifecycle, on the Loc entity. A
     * `loc_add` onto a tile whose same-layer loc was `loc_del`ed does not make
     * a second loc; it is `World.changeLoc` on the removed static one
     * (LocOps.ts LOC_ADD: `getLocsUnsafe` includes inactive locs), and every
     * mutation after the first only calls `setLifeCycle(duration)`
     * (World.ts changeLoc/removeLoc). What the timer does when it runs out is
     * fixed by the entity, not by the last opcode: a map-square loc goes back
     * to its `baseInfo` (Loc.turn: `revertLoc`, or `addLoc` -> `Zone.addLoc`
     * -> `loc.revert()`), an added loc is removed. So the FIRST entry's target
     * — the tile as it was before anything pending touched it — stands, and a
     * re-statement moves only the delay. Replacing the target instead is what
     * lost a loc for good: `loc_del(N)` then `loc_add(same tile, same shape,
     * M)` (LostCity doubledoors.rs2 open_double_doors_left2's inviswall) turned
     * "put the door leaf back" into "remove the inviswall", and every Legends
     * double door vanished for the session after one swing. A door closed
     * again had the mirror bug: the open leaf's "remove" became "put the open
     * leaf back" 500 ticks later.
     *
     * Two re-statements end the lifecycle instead, as `setLifeCycle(-1)` does:
     * a "forever" duration, and a `loc_del` of an added loc — World.removeLoc
     * makes a DESPAWN loc's removal permanent. The second is told apart from a
     * `loc_change` of the added loc by looking: after a delete nothing stands
     * on the key.
     *
     * Matched on tile and shape, which together are what `loc_add` addresses:
     * one shape per tile is the scene's own rule (`ToriRSServer_SceneFindLocExact`
     * takes exactly that pair).
     */
    for( int i = 0; i < TORIRSSERVER_LOC_REVERT_MAX; i++ )
    {
        struct ToriRSServerLocRevert* entry = &srv->loc_reverts[i];

        if( !entry->active )
            continue;
        if( entry->x != x || entry->z != z || entry->level != level ||
            entry->shape != shape )
            continue;
        if( forever )
        {
            entry->active = 0;
            return 1;
        }
        if( entry->loc_id < 0 && loc_id >= 0 && !world_loc_key_live(srv, x, z, level, shape) )
        {
            entry->active = 0;
            return 1;
        }
        entry->delay = duration + 1;
        return 1;
    }
    if( forever )
        return 1;
    for( int i = 0; i < TORIRSSERVER_LOC_REVERT_MAX; i++ )
    {
        struct ToriRSServerLocRevert* entry = &srv->loc_reverts[i];

        if( entry->active )
            continue;
        entry->active = 1;
        /* +1 for the same reason p_delay has one: the rest of this tick plus
         * `duration` more (docs/osrs230_mockserver.md §3.10). */
        entry->delay = duration + 1;
        entry->loc_id = loc_id;
        entry->shape = shape;
        entry->angle = angle;
        entry->x = x;
        entry->z = z;
        entry->level = level;
        return 1;
    }
    fprintf(stderr, "torirsserver: the loc revert table is full; %d will not change back\n",
            loc_id);
    return 0;
}

/*
 * Drop the objs whose flight time has run out.
 *
 * The reference's `objDelayedQueue`, which it drains in the same phase. Splitting
 * a non-stackable pile into singles is `ToriRSServer_WorldObjAdd`'s caller's job
 * everywhere else in this server, and it is not done here for one reason: the
 * only thing that arms an entry is ammo, `inv_dropitem_delayed` is always called
 * with a count the reference has already decided is one pile, and a stack of ten
 * arrows on the floor is one pile in the reference too.
 */
void
ToriRSServer_WorldObjDelayed(struct ToriRSServer* srv)
{
    for( int i = 0; i < TORIRSSERVER_OBJ_DELAYED_MAX; i++ )
    {
        struct ToriRSServerObjDelayed* entry = &srv->obj_delayed[i];

        if( !entry->active )
            continue;
        /* In a zone the script debugger halted the countdown waits with
         * everything else there: a stump stays a stump, an arrow stays in
         * the air. */
        if( TORIRSSERVER_DEBUG_HALTED(srv, entry->x, entry->z, entry->level) )
            continue;
        if( --entry->delay > 0 )
            continue;
        entry->active = 0;
        ToriRSServer_WorldObjAddOwned(srv,
                                      entry->owner_name37 ? TORIRSSERVER_GROUND_OWNER_PLAYER
                                                          : TORIRSSERVER_GROUND_OWNER_NONE,
                                      entry->owner_name37, entry->obj_id, entry->count, entry->x,
                                      entry->z, entry->level, entry->duration);
    }
}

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
    int level)
{
    assert(srv);

    if( delay <= 0 )
    {
        ToriRSServer_WorldObjAddOwned(
            srv, owner ? TORIRSSERVER_GROUND_OWNER_PLAYER : TORIRSSERVER_GROUND_OWNER_NONE,
            owner ? owner->name37 : 0, obj_id, count, x, z, level, duration);
        return 1;
    }
    for( int i = 0; i < TORIRSSERVER_OBJ_DELAYED_MAX; i++ )
    {
        struct ToriRSServerObjDelayed* entry = &srv->obj_delayed[i];

        if( entry->active )
            continue;
        entry->active = 1;
        /* +1 for the same reason a loc revert has one: the rest of this tick
         * plus `delay` more (docs/osrs230_mockserver.md §3.10). */
        entry->delay = delay + 1;
        entry->duration = duration;
        entry->obj_id = obj_id;
        entry->count = count;
        entry->x = x;
        entry->z = z;
        entry->level = level;
        entry->owner_name37 = owner ? owner->name37 : 0;
        return 1;
    }
    fprintf(stderr, "torirsserver: the delayed-drop table is full; %d x%d never lands\n",
            obj_id, count);
    return 0;
}

/**
 * 8. Loc reverts, delayed drops, obj respawns, and the zone membership reconcile.
 *
 * The reference's zone phase, in its order: the world's own timers first, then
 * the zones are brought into agreement with where everything now stands. What it
 * deliberately does *not* do any more is send anything — the per-client flush is
 * phase 10's `ToriRSServer_ZoneUpdatePlayer`, which is where the reference puts
 * `updateZones()` too.
 */
static void
phase_zones(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;

    ToriRSServer_WorldLocReverts(srv);
    ToriRSServer_WorldObjDelayed(srv);
    ground_tick(srv);
    ToriRSServer_ZoneSyncNpcs(srv);
    ToriRSServer_ZoneSyncObjs(srv);
    /* And the players. Membership is what lets a client's area be built by
     * asking the map "who is in the zones I hold" instead of walking the pool
     * and testing a tile radius. */
    ToriRSServer_ZoneSyncPlayers(srv);

    /*
     * Then each client's own view of it, built once and read three times.
     *
     * Here rather than in phase_client_out, and that is the whole ordering
     * argument: PLAYER_INFO, NPC_INFO and the zone flush all read
     * `player->area`, so it has to be current before the first of them runs
     * and identical for all three. It used to be rebuilt inside
     * `ToriRSServer_ZoneUpdatePlayer`, which comes *after* both entity streams.
     */
    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        if( !player->world )
            continue;
        ToriRSServer_PlayerzonemapMove(player);
    }
}

/**
 * 9. Recompute what the client needs to be told about.
 *
 * The rebuild check lives here rather than in phase 10 because the placement
 * PLAYER_INFO writes depends on the new origin zone, so it has to be decided
 * before any encoding starts.
 */
/*
 * Observation coordinates for every player (docs/SAILING_PLAN.md S2.4).
 *
 * `obs_*` is where a player is to be SEEN, which is not where they stand: a
 * player on a vessel deck stands in the map-instance pool, hundreds of squares
 * off the real map, and the projection through the hull transform is the only
 * frame they and a shore player share.
 *
 * `obs_jumped` records that the projection moved independently of this
 * player's own feet — the offset changing IS that motion, since obs = own +
 * off and own motion is exactly what the walk steps describe. Boarding,
 * disembarking, a plane change and a moving hull all land here, and the
 * PLAYER_INFO encoder turns every one of them into remove-and-re-add rather
 * than into a step it cannot express (plan risk R1).
 */
/*
 * One npc's projection, factored out because it is needed at two moments that
 * are not the same moment (docs/sailing_coverage.csv SAIL-50).
 *
 * The per-tick sweep below is the one that matters for the wire. The other is
 * `npc_spawn`, which stands an npc on a tile no sweep has projected yet: an
 * encoder reached in between — every selftest that builds a world and encodes
 * without ticking — would read the previous occupant's projection, or 0,0 for
 * a fresh slot, and place the npc there.
 *
 * `ToriRSServer_WorldNpcTeleport` deliberately does not call it. It runs in a
 * movement phase and the sweep is the first thing `phase_info` does, so the
 * ordering already covers it — and the npc struct carries no back-pointer to
 * its world, so giving it one would be a signature change for nothing.
 */
void
ToriRSServer_WorldNpcRefreshObservation(
    struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc)
{
    struct ToriRSServerVessel* vessel;
    int prev_off_x;
    int prev_off_z;
    int prev_off_level;
    int fine_x = 0;
    int fine_z = 0;

    assert(srv);
    assert(npc);

    prev_off_x = npc->obs_off_x;
    prev_off_z = npc->obs_off_z;
    prev_off_level = npc->obs_off_level;

    vessel = ToriRSServer_VesselAtTile(srv, npc->x, npc->z);
    if( vessel )
    {
        ToriRSServer_VesselDeckTileToRoot(vessel, npc->x, npc->z, &fine_x, &fine_z);
        npc->obs_x = fine_x >> 7;
        npc->obs_z = fine_z >> 7;
        npc->obs_level = vessel->level;
    }
    else
    {
        npc->obs_x = npc->x;
        npc->obs_z = npc->z;
        npc->obs_level = npc->level;
    }
    npc->obs_off_x = npc->obs_x - npc->x;
    npc->obs_off_z = npc->obs_z - npc->z;
    npc->obs_off_level = npc->obs_level - npc->level;
    npc->obs_jumped = npc->obs_off_x != prev_off_x || npc->obs_off_z != prev_off_z ||
                      npc->obs_off_level != prev_off_level;
}

void
ToriRSServer_WorldRefreshObservation(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;

    assert(srv);
    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        struct ToriRSServerVessel* vessel;
        int prev_off_x = player->obs_off_x;
        int prev_off_z = player->obs_off_z;
        int prev_off_level = player->obs_off_level;
        int fine_x = 0;
        int fine_z = 0;

        vessel = ToriRSServer_VesselAtTile(srv, player->x, player->z);
        if( vessel )
        {
            ToriRSServer_VesselDeckTileToRoot(vessel, player->x, player->z, &fine_x, &fine_z);
            player->obs_x = fine_x >> 7;
            player->obs_z = fine_z >> 7;
            player->obs_level = vessel->level;
        }
        else
        {
            player->obs_x = player->x;
            player->obs_z = player->z;
            player->obs_level = player->level;
        }
        player->obs_off_x = player->obs_x - player->x;
        player->obs_off_z = player->obs_z - player->z;
        player->obs_off_level = player->obs_level - player->level;
        player->obs_jumped = player->obs_off_x != prev_off_x ||
                             player->obs_off_z != prev_off_z ||
                             player->obs_off_level != prev_off_level;

        /* The sailing UI's aboard state follows this loop's own VesselAtTile
         * answer, so the flags and the projection cannot disagree about being
         * aboard. Each is written only on change (the carriers transmit on
         * write, and the sidepanel's onvartransmit hooks redraw on them):
         *   - the combat tab's switch (varbit 19153, cs2 8583 shows 593:46);
         *   - the sidepanel's own aboard flag (19104 — 8757's "Not on boat"
         *     gate), the boarded boat TYPE (19137 — the panel's name-table
         *     key, fed the hull's config id), and the hull HP bar
         *     (19181/19177, from the vessel's own integrity). */
        {
            const struct ToriRSServerIds* ids = ToriRSServer_Ids();
            int was_aboard = ids->varbit_sailing_on_boat >= 0
                ? ToriRSServer_VarbitGet(player, ids->varbit_sailing_on_boat) : 0;
            int was_move_mode = ids->varbit_sailing_move_mode >= 0
                ? ToriRSServer_VarbitGet(player, ids->varbit_sailing_move_mode) : 0;
            int at_helm = vessel && player->navigating_vessel == vessel->index &&
                player->navigating_vessel_serial == vessel->serial;
            int combined=vessel && vessel->config_id>=1 && vessel->config_id<=4;
            int at_sails=at_helm && combined;
            int operating_hotspot=-1;
            if( vessel && !at_helm )
                for( int slot=0; slot<13; ++slot )
                    if( ToriRSServer_MapInstanceVarGet(vessel->instance,8+slot*7) &&
                        ToriRSServer_MapInstanceVarGet(vessel->instance,8+slot*7+5)==player->pid+1 )
                    { operating_hotspot=slot; break; }
            int hotspot_bit=ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT,"varbit_sailing_facility_hotspot_number");
            if( hotspot_bit>=0 && ToriRSServer_VarbitGet(player,hotspot_bit)!=operating_hotspot+1 )
                ToriRSServer_VarbitSetOn(srv,player,hotspot_bit,operating_hotspot+1);
            int combat_data=ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP,"varp_sailing_combat_facility_data");
            int at_cannon=operating_hotspot>=0 && combat_data>=0 && ToriRSServer_Varp(player, combat_data)>0;
            for( int slot=0; slot<13; ++slot )
            {
                char key[80];
                snprintf(key,sizeof(key),"sailing_sidepanel_player_at_facility_%d",slot);
                int id=ToriRSServer_ContentVarSymbol(TORIRSSERVER_PACK_VARBIT,key);
                int value=operating_hotspot==slot;
                if( id>=0 && ToriRSServer_VarbitGet(player,id)!=value )
                    ToriRSServer_VarbitSetOn(srv,player,id,value);
            }
            int aboard_count = 0;
            if( vessel )
                for( int p = 0; p < TORIRSSERVER_PLAYER_MAX; ++p )
                    if( srv->players[p].active && ToriRSServer_VesselAtTile(
                        srv, srv->players[p].x, srv->players[p].z) == vessel ) aboard_count++;
            struct
            {
                int varbit;
                int want;
            } sync[] = {
                { ids->varbit_sailing_switch, vessel != NULL },
                { ids->varbit_sailing_on_boat, vessel != NULL },
                { ids->varbit_sailing_boat_type, vessel ? vessel->config_id - 1 : 0 },
                { ids->varbit_sailing_locked_in, at_helm ? (combined ? 3 : 1) : at_sails ? 2 : at_cannon ? 4 : 0 },
                { ids->varbit_sailing_move_mode, vessel ?
                    (vessel->reversing ? 3 : vessel->sails_set ?
                        (vessel->speed_tier > 1 ? 2 : 1) : 0) : 0 },
                { ids->varbit_sailing_sail_toggle, vessel ? vessel->sails_set : 0 },
                { ids->varbit_sailing_helm_status, vessel ? (at_helm ? 2 : 1) : 0 },
                { ids->varbit_sailing_player_at_helm, at_helm },
                { ids->varbit_sailing_player_at_sails, at_sails },
                /* Role (19233, four bits) has exactly four values the cache
                 * gives a meaning to, and a passenger's is 3, not 2.
                 *
                 * The rendering side is the constraint: every crew NPC aboard
                 * a hull is a `multivarbit=sailing_sidepanel_player_role`
                 * shell (npc 15255 sailing_crew_generic_1_ship and its nine
                 * siblings), and both this client's resolver
                 * (`VarPManager_ResolveTransform`) and the reference's
                 * (deob class393, `configs[value]` while
                 * `value < length - 1`) index the transform table BY THE
                 * VALUE. The shells state multinpc1/4/7 = *_ship_no_op and
                 * multinpc11 = *_ship_op with every other slot -1, i.e. a
                 * drawn crew member only at 0, 3, 6 and 10; 2 resolved to -1
                 * and a passenger saw an empty deck.
                 *
                 * Which value is which comes from the cache's own consumers:
                 * cs2 8732 torirs_sailing_facility_row_state tests = 10 and
                 * = 6, and the captain-only affordances (8732's build/assign
                 * gate, torirs_sailing_facility_row_draw's Assign button and
                 * torirs_sailing_edit_navigator_btn) test = 10 alone. So 10 is
                 * the captain, 6 the granted navigator, 0 the not-aboard
                 * default this table already writes when `vessel` is NULL, and
                 * 3 is the only remaining rendered value — the aboard guest.
                 * The bit layout says the same thing: 3, 6 and 10 are
                 * 0b0011/0b0110/0b1010, one shared "aboard" bit plus one role
                 * bit, and 2 is that aboard bit with no role at all. */
                { ids->varbit_sailing_player_role, vessel ?
                    (vessel->owner_uid == 0 || vessel->owner_uid == player->pid + 1 ? 10 :
                     ToriRSServer_VesselCanNavigate(srv, player, vessel) ? 6 : 3) : 0 },
                { ids->varbit_sailing_players_aboard, aboard_count },
                { ids->varbit_sailing_hotspot0, vessel ? vessel->facility[3] : 0 },
                { ids->varbit_sailing_hotspot1, vessel ? vessel->facility[4] : 0 },
                { ids->varbit_sailing_hotspot2, vessel ? vessel->facility[5] : 0 },
                { ids->varbit_sailing_hotspot3, vessel ? vessel->facility[6] : 0 },
                { ids->varbit_sailing_hotspot4, vessel ? vessel->facility[7] : 0 },
                { ids->varbit_sailing_hotspot5, vessel ? vessel->facility[8] : 0 },
                { ids->varbit_sailing_hotspot6, vessel ? vessel->facility[9] : 0 },
                { ids->varbit_sailing_hotspot7, vessel ? vessel->facility[10] : 0 },
                { ids->varbit_sailing_hotspot8, vessel ? vessel->facility[11] : 0 },
                { ids->varbit_sailing_hotspot9, vessel ? vessel->facility[12] : 0 },
                { ids->varbit_sailing_hotspot10, vessel ? vessel->facility[13] : 0 },
                { ids->varbit_sailing_hotspot11, vessel ? vessel->facility[14] : 0 },
                { ids->varbit_sailing_hotspot12, vessel ? vessel->facility[15] : 0 },
                { ids->varbit_sailing_hull_hp_max, vessel ? vessel->hp_max : 0 },
                { ids->varbit_sailing_hull_hp, vessel ? vessel->hp : 0 },
                { ids->varbit_sailing_name_descriptor,
                  vessel ? vessel->name_descriptor : 0 },
                { ids->varbit_sailing_name_noun, vessel ? vessel->name_noun : 0 },
                /* Facilities: the hull's OWN slots, set by whoever furnished
                 * the deck (content's [proc,sailing_deck_built] records what
                 * it placed, 1-based). The sail, helm and hull varbits are a
                 * ZERO-based index into the boat row's option columns: cs2
                 * 9026 / 8765 / 8817 read db_getfield(varp5117, column,
                 * varbit) directly, while the hotspot varbits below are
                 * 1-based (they subtract one). RSProx index 4407 never writes
                 * 19154/19155/19168 for the raft or Will and Anne's boat --
                 * their stock parts are option 0 -- and a 1 here pointed the
                 * single-option intro boat past its only row (an empty
                 * Facilities tab) and the raft at its second sail. */
                { ids->varbit_sailing_facility_sail,
                  vessel && vessel->facility[TORIRSSERVER_VESSEL_FACILITY_SAIL] > 0
                      ? vessel->facility[TORIRSSERVER_VESSEL_FACILITY_SAIL] - 1 : 0 },
                { ids->varbit_sailing_facility_helm,
                  vessel && vessel->facility[TORIRSSERVER_VESSEL_FACILITY_HELM] > 0
                      ? vessel->facility[TORIRSSERVER_VESSEL_FACILITY_HELM] - 1 : 0 },
                { ids->varbit_sailing_facility_hull,
                  vessel && vessel->facility[TORIRSSERVER_VESSEL_FACILITY_HULL] > 0
                      ? vessel->facility[TORIRSSERVER_VESSEL_FACILITY_HULL] - 1 : 0 },
                /* Stats tab, movement block — the mover's own numbers, fine
                 * units per tick (tier * 64; the panel shows /128 as tiles).
                 * Live: ::speedup/::speeddown change the tier and the next
                 * tick's sync moves the readout. */
                { ids->varbit_sailing_base_speed,
                  vessel ? vessel->base_speed_fine : 0 },
                { ids->varbit_sailing_speed_cap,
                  vessel ? vessel->speed_cap_fine : 0 },
            };
            /* The boat's own sailing_boat DBROW rides a whole varp (5117):
             * the panel indexes every facility option column through it.
             * Player tiers 1..3 map to raft/skiff/sloop; anything else (the
             * wire-sized capture hulls) has no row and clears it. */
            int boat_row = 0;

            if( vessel && vessel->config_id == 1 )
                boat_row = ids->dbrow_sailing_boat_raft;
            else if( vessel && vessel->config_id == 2 )
                boat_row = ids->dbrow_sailing_boat_skiff;
            else if( vessel && vessel->config_id == 3 )
                boat_row = ids->dbrow_sailing_boat_sloop;
            else if( vessel && vessel->config_id == 4 )
                boat_row = ids->dbrow_sailing_boat_will_anne;
            if( boat_row < 0 )
                boat_row = 0;
            if( ids->varp_sailing_boat_row >= 0 &&
                ToriRSServer_Varp(player, ids->varp_sailing_boat_row) != boat_row )
                ToriRSServer_WorldSetVarpOn(srv, player, ids->varp_sailing_boat_row,
                                            boat_row);

            for( size_t i = 0; i < sizeof(sync) / sizeof(sync[0]); i++ )
            {
                if( sync[i].varbit < 0 ||
                    ToriRSServer_VarbitGet(player, sync[i].varbit) == sync[i].want )
                    continue;
                ToriRSServer_VarbitSetOn(srv, player, sync[i].varbit, sync[i].want);
                if( srv->verbose )
                    fprintf(stderr, "torirsserver: sailing varbit %d -> %d\n",
                            sync[i].varbit, sync[i].want);
            }
            /* The sails' anims follow the move mode whatever changed it (a
             * sidepanel press, the helm let go, an arrival): content plays
             * the change's transition seqs and synth on this tick and the
             * steady seqs on the next (RSProx index 4407 [481]/[482],
             * [1390]/[1391], [1527]). -1 for the old mode is a fresh
             * boarding: only the steady seqs, a tick later ([1314]). */
            if( vessel && ids->varbit_sailing_move_mode >= 0 && srv->scripts_ok &&
                (was_aboard == 0 || was_move_mode != ToriRSServer_VarbitGet(player, ids->varbit_sailing_move_mode)) )
            {
                struct ToriRSServerPlayer* previous_active = srv->active_player;
                int32_t mode_args[2];

                mode_args[0] = was_aboard == 0 ? -1 : was_move_mode;
                mode_args[1] = ToriRSServer_VarbitGet(player, ids->varbit_sailing_move_mode);
                ToriRSServer_WorldSetActive(srv, player);
                ToriRSServer_ScriptsRunProc(srv, "[proc,sailing_sail_mode_changed]", mode_args, 2);
                ToriRSServer_WorldSetActive(srv, previous_active);
            }
            /* A boarding or a disembark that content did not frame itself
             * (a cheat, an evacuation) still swaps the stone. Content's own
             * frames mount the panel on the move's tick (RSProx index 4407
             * [1313], [1536]: one if_opensub each) and say so in
             * sailing_sidepanel_visible (19151): a second mount here would
             * resend the opensub and its whole event list. */
            int panel_bit = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT,
                                                       "varbit_sailing_sidepanel_visible");
            int panel_up = panel_bit >= 0 ? ToriRSServer_VarbitGet(player, panel_bit) : -1;
            if( was_aboard != (vessel != NULL) && srv->scripts_ok &&
                (vessel ? panel_up != 1 : panel_up != 0) )
            {
                struct ToriRSServerPlayer* previous_active = srv->active_player;
                ToriRSServer_WorldSetActive(srv, player);
                ToriRSServer_ScriptsRunProc(srv, vessel ? "[proc,sailing_sidepanel_open]"
                    : "[proc,sailing_sidepanel_close]", NULL, 0);
                ToriRSServer_WorldSetActive(srv, previous_active);
            }
        }
    }

    /*
     * And the npcs, by the same rule and in the same pass
     * (docs/sailing_coverage.csv SAIL-50).
     *
     * Here rather than in the npc mover for the reason the player loop is here:
     * every observer's NPC_INFO this tick has to agree about where a deckhand
     * was, and the streams all run after this point. A deck npc whose
     * projection is recomputed per observer would be at two places in one tick.
     *
     * The whole slot array rather than a live list because there is no live
     * list; 4096 slots once per tick is a rounding error next to the per-player
     * work that follows, and it is paid whether or not a vessel exists — the
     * OUTPUT for a vessel-free world is obs == own, which is what makes the
     * encoders byte-identical to their pre-sailing selves.
     */
    for( int slot = 0; slot < TORIRSSERVER_NPC_MAX; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];

        if( !npc->active )
            continue;
        ToriRSServer_WorldNpcRefreshObservation(srv, npc);
    }
}

static void
phase_info(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;

    /* Every move of the tick is made: a held face's reset goes in this
     * tick's masks. */
    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
        player_face_hold(player);

    /* Before anything is encoded, so all three streams of every observer read
     * one snapshot of where everybody was this tick. */
    ToriRSServer_WorldRefreshObservation(srv);

    /*
     * `TORIRSSERVER_ANIM_TRACE=1` — what a tick is about to ENCODE, per player.
     *
     * Here rather than in the encoder because this is the last point at which
     * a mask is still a mask: `phase_cleanup` drops `masks`, `anim_id` and
     * `place_dirty` immediately after, so anything that reads them from outside
     * a tick reads the wrong thing and reads it silently.
     *
     * It exists because the ladder animation "worked" by every server-side
     * measure and drew nothing. One line of this said why: `anim=828 place=1
     * level=1` in a single encode — the climb and the arrival on the new plane
     * in one PLAYER_INFO. Any "the entity did not do the thing" bug in a mask
     * (anim, spotanim, say, hits) is one env var from being answered the same
     * way. See `~climb_ladder_anim` in ladders_stairs/scripts/ladders.rs2.
     */
    {
        static int trace_on = -1;

        if( trace_on < 0 )
            trace_on = getenv("TORIRSSERVER_ANIM_TRACE") != NULL;
        if( trace_on )
        {
            struct ToriRSServerPlayer* traced;

            TORIRSSERVER_FOR_EACH_PLAYER(srv, traced)
                fprintf(stderr,
                        "[anim-trace] tick=%d encode masks=0x%03x anim=%d place=%d level=%d "
                        "%d,%d\n",
                        srv->tick, traced->masks, traced->anim_id, traced->place_dirty,
                        traced->level, traced->x, traced->z);
        }
    }

    /* Derived client state, recomputed before anything is encoded. Cheap, and
     * it only writes when a value actually moved — so a quiet tick sends
     * nothing. */
    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        if( player->login_scene_pending || player->rebuild_scene_pending )
            continue;
        ToriRSServer_WorldSetActive(srv, player);
        ToriRSServer_WorldSyncCombatVarbits(srv);
    }
    /* One origin per player now: this walks every player and rebuilds only the
     * windows whose owners crossed their own margin — see maybe_rebuild. */
    maybe_rebuild(srv);
}

/*
 * Region music.
 *
 * The client cache names the tracks and says which varp bit records each
 * unlock, but it does not say which map square plays which track -- that is
 * server data and no cache carries it. `torirs_server_music_regions.gen.h` is a join
 * of a community region table with the cache's own DBTable 44; see
 * `tools/gen_music_regions.py` for provenance and `docs/AUDIO_ACCURACY.md` §2.
 *
 * A mapped square first unlocks its track if necessary, then starts it and
 * names it in the music tab. The unlock bit is a real varp bit the
 * music-player interface reads, so writing it is what makes the track
 * selectable afterwards rather than merely audible now. A MIDI_SONG has only
 * an archive id, so it cannot by itself populate the tab's display name.
 */
const struct ToriRSServerMusicRegion*
ToriRSServer_MusicForRegion(int region)
{
    /* The table is sorted by region, so this is a binary search rather than a
     * 433-entry walk on every map-square crossing. */
    int lo = 0;
    int hi = k_ToriRSServer_MusicRegionCount - 1;

    while( lo <= hi )
    {
        int mid = (lo + hi) / 2;
        int at = k_ToriRSServer_MusicRegions[mid].region;
        if( at == region )
            return &k_ToriRSServer_MusicRegions[mid];
        if( at < region )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/*
 * The map square whose music this player should be hearing.
 *
 * Ordinarily the one they are standing on. Inside a map instance it is the one
 * the instance was *copied from*, and that difference is the whole reason this
 * function exists: `mapinstance_scan_pool` hands out squares from x >= 100, a
 * band chosen precisely because the real map does not reach it, so an
 * instanced player's own square is an address no music table has ever
 * described. Every instanced encounter in the game was therefore silent — not
 * "wrong track", no track — and the silence was indistinguishable from one of
 * the ~65,000 unmapped squares that are silent on purpose.
 *
 * The template square is the address that means something: docs/audio/
 * music_regions.tsv maps 9043 to Inferno because 9043 is where the Inferno's
 * map data lives, which is what `map_instance_setchunk` points at.
 *
 * This resolves per crossing rather than being cached on the player, and it
 * needs no invalidation: the latch in `ToriRSServer_WorldUpdateMap` fires on the
 * destination square, so entering, leaving and being rebuilt into a different
 * instance all re-ask. Walking between two destination squares of one instance
 * re-asks too and gets the same source, which the `music_track` compare below
 * already turns into a no-op.
 */
void
ToriRSServer_RegionSquareFor(
    struct ToriRSServerPlayer* player,
    int* out_map_x,
    int* out_map_z)
{
    int x;
    int z;
    int level;

    ToriRSServer_RegionTileFor(player, &x, &z, &level);
    *out_map_x = x >> 6;
    *out_map_z = z >> 6;
}

void
ToriRSServer_RegionTileFor(
    struct ToriRSServerPlayer* player,
    int* out_x,
    int* out_z,
    int* out_level)
{
    int handle = ToriRSServer_MapInstanceFind(player->x, player->z);
    int src_x;
    int src_z;
    int src_level;

    *out_x = player->x;
    *out_z = player->z;
    *out_level = player->level;
    if( handle == 0 )
        return;
    if( !ToriRSServer_MapInstanceSourceTile(handle, player->level, player->x, player->z, &src_x,
                                         &src_z, &src_level) )
        return; /* inside the reservation but on a zone nothing was copied to */
    *out_x = src_x;
    *out_z = src_z;
    *out_level = src_level;
}

/*
 * Music areas smaller than a square. A square plays one track, but some
 * places inside one play their own: the Forsaken Tower starts its track on the
 * step through its door and keeps it on every floor while the square around it
 * plays Rugged Terrain (RSProx index 4424 [573] -> [574]). The rectangles are
 * docs/audio/music_areas.tsv, a handful, so a scan answers.
 */
int
ToriRSServer_MusicAreaAt(
    int x,
    int z,
    int level)
{
    int i;

    for( i = 0; i < k_ToriRSServer_MusicAreaCount; i++ )
    {
        const struct ToriRSServerMusicArea* a = &k_ToriRSServer_MusicAreas[i];

        if( x >= a->x1 && x <= a->x2 && z >= a->z1 && z <= a->z2 && level >= a->level_min &&
            level <= a->level_max )
            return i;
    }
    return -1;
}

const struct ToriRSServerMusicRegion*
ToriRSServer_MusicForTile(
    int x,
    int z,
    int level)
{
    int area = ToriRSServer_MusicAreaAt(x, z, level);

    if( area >= 0 )
        return &k_ToriRSServer_MusicAreas[area].track;
    return ToriRSServer_MusicForRegion(((x >> 6) << 8) | (z >> 6));
}

/**
 * The world's ambient bed for a map square.
 *
 * There is no region->soundscape table in any cache — the mapping is server
 * data and no copy of it survives, exactly as `gen_music_regions.py` says of
 * the music one — so this is not a lookup. It is one placeholder bed for the
 * whole world, kept because otherwise nothing reaches the group-15 decoder,
 * the multi-loop path or the timed random sets, and a subsystem nothing
 * reaches is one nobody notices is broken. Soundscape 1 is the record whose
 * four random sets `test_soundscape` transcribes; `TORIRSSERVER_AMBIENT=<id>`
 * picks another and `-1` silences it.
 *
 * What *is* keyed per square is the exception: a script may own its square's
 * ambience (`ambientsound`), and this must not talk over it. The QBD arena is
 * the case that motivated the split — a foreign rev-727 region whose cave
 * noise is authored as loc ambient emitters on its own scenery, so the
 * placeholder underneath it is a second soundscape from the wrong game.
 *
 * `ambient_script_map_*` is the square that claim was made for. While the
 * player is still on it, the world bed stays out of the way; stepping off it
 * releases the claim and the bed comes back. That comparison, rather than a
 * "has a script spoken" flag, is what makes this independent of whether the
 * latch runs before or after the script inside the entering tick.
 */
void
ToriRSServer_AmbientEnterRegion(
    struct ToriRSServerPlayer* player,
    int map_x,
    int map_z)
{
    const char* override;
    int scape;

    if( player->ambient_script_map_x == map_x && player->ambient_script_map_z == map_z )
        return;

    player->ambient_script_map_x = -1;
    player->ambient_script_map_z = -1;

    override = getenv("TORIRSSERVER_AMBIENT");
    scape = override ? atoi(override) : 1;
    if( scape < 0 || player->ambient_scape == scape )
        return;

    player->ambient_scape = scape;
    ToriRSServer_SendAmbientsoundStart(player, scape, 1);
}

/*
 * A music row's unlock flag is NOT (varp, bit). DBTable 44's `music:variable`
 * column (what tools/gen_music_regions.py dumps into the `varp` field) is a
 * two-part key, (variable, bit), whose first half is an INDEX, 1..27, into the
 * 27 `musicmulti_N` words. The cache's own reader says so: clientscript 7305
 * (OSRS-Content scripts/torirs_music_varp_get.cs2) maps variable 1 to
 * %varp_musicmulti_1 ... 27 to %varp_musicmulti_27, and content's shared
 * writer `[proc,music_unlock]` (interface_music/scripts/music.rs2) has the same
 * switch. Writing the index as a varp id unlocked nothing and wrote bits into
 * whatever varp shared the number: "Welcome to the Theatre" (variable 18, bit
 * 8) set bit 8 of varp 18, `musicplay`, which the music tab read back as an
 * unknown play mode (256) and the track stayed locked.
 *
 * Index 0 has no word (the cache's switch starts at 1), so it is -1 here.
 */
static const int k_music_variable_varps[] = {
    -1,  20,  21,  22,  23,   24,   25,   298,  311,  346,  414,  464,  598,  662,
    721, 906, 1009, 1338, 1681, 2065, 2237, 2950, 3418, 3575, 4066, 4411, 4944, 5238,
};

int
ToriRSServer_MusicVariableVarp(int variable)
{
    if( variable < 1 ||
        variable >= (int)(sizeof(k_music_variable_varps) / sizeof(k_music_variable_varps[0])) )
        return -1;
    return k_music_variable_varps[variable];
}

/*
 * The music clock and the tab's label, as Jagex sends them (RSProx, rev 237
 * and 238: every song send over 60 Colosseum sessions; README §15 of
 * docs/rsprox-analysis/colosseum).
 *
 * A song with a row in the cache's music table is a track. Starting one writes
 * `music_current_track` (varp 3883) to its row -- sent only when it moves --
 * and every send of a track is followed by clientscript 3932, which draws the
 * music tab's label from that varp. Rev 234 sent an IF_SETTEXT of the name
 * instead; 237 and 238 never do.
 *
 * The server times the track: `duration` + 1 ticks after the varp moved to its
 * row (98/98 for song 782's 549, 91/91 for 787's 435, 90/90 for 811's 398, and
 * every region track checked; a re-send of the same track does not restart
 * it), it writes the varp -1 and sends song 147 with fade-out speed 20, and
 * two ticks later the track again with no fades, the varp back and 3932
 * (334/335). Whatever moves the varp in between -- another track, content's
 * stop writing -1 -- owns the music, and the clock lets go.
 */
enum
{
    MUSIC_TABLE = 44,
    MUSIC_COL_DISPLAYNAME = 1,
    MUSIC_COL_DURATION = 3,
    MUSIC_COL_MIDI = 4,
    MUSIC_COL_VARIABLE = 5,
    MUSIC_COL_AREA = 7,
    MUSIC_COL_HIDDEN = 9,
    MUSIC_COL_SECONDARY = 11,
    MUSIC_SILENCE_SONG = 147,
    MUSIC_NOW_PLAYING_SCRIPT = 3932,
    MUSIC_AREA_MEMBERS_MAX = 64,
};

static int
music_current_track_varp(void)
{
    static int varp = -2;

    if( varp == -2 )
        varp = ToriRSServer_WorldVarp("varp_music_current_track");
    return varp;
}

static int
music_cell(
    const struct ToriRSServerDbRow* row,
    int col)
{
    const struct ToriRSServerDbRowColumn* cell = ToriRSServer_DbRowColumn(row, col);

    return cell && cell->count > 0 ? cell->values[0].value : -1;
}

/* A music row's group of tracks (`music:area`), or -1. */
static int
music_area(int row_id)
{
    const struct ToriRSServerDbRow* row = row_id >= 0 ? ToriRSServer_DbRow(row_id) : NULL;

    return row ? music_cell(row, MUSIC_COL_AREA) : -1;
}

/* Every row of music area `area`, by row id; the count. */
static int
music_area_members(
    int area,
    int* rows,
    int max)
{
    int const count = ToriRSServer_DbRowCount(MUSIC_TABLE);
    int n = 0;

    assert(area >= 0);
    assert(rows);
    for( int i = 0; i < count && n < max; i++ )
    {
        const struct ToriRSServerDbRow* row = ToriRSServer_DbRowInTable(MUSIC_TABLE, i);

        if( row && music_cell(row, MUSIC_COL_AREA) == area )
            rows[n++] = row->row_id;
    }
    return n;
}

/*
 * One of a music area's tracks, other than `not_row` (-1 for any), uniformly.
 *
 * A map square plays its AREA, not one track: the cache's music table groups
 * tracks (`music:area`, with an `area_default`) and Jagex picks among the
 * group. Varrock's area 4 is Adventure, Garden, Medieval and Spirit, and over
 * every rev 241 recording on the index the track first sent on walking into
 * it is each of the four about equally (17 / 18 / 18 / 19), the default no
 * more than the rest (92 area entries of 295 were the default, the share a
 * uniform pick gives). A track that ends hands over to another of the group
 * (34 of 38 recorded track ends), never outside it. -1 when the area has only
 * `not_row`.
 */
static int
music_area_pick(
    struct ToriRSServerPlayer* player,
    int area,
    int not_row)
{
    int rows[MUSIC_AREA_MEMBERS_MAX];
    int candidates[MUSIC_AREA_MEMBERS_MAX];
    int const n = music_area_members(area, rows, MUSIC_AREA_MEMBERS_MAX);
    int c = 0;

    for( int i = 0; i < n; i++ )
        if( rows[i] != not_row )
            candidates[c++] = rows[i];
    if( c == 0 )
        return -1;
    return candidates[ToriRSServer_RandomFrom(ToriRSServer_WorldPlayerRandom(player), 0, c - 1)];
}

/*
 * The track's unlock, when the player has not got it: the bit of its music
 * variable (`music:variable`, an index into the musicmulti words) and the line,
 * as Jagex sends both for any track played -- a scene's own track included
 * (RSProx index 4408 [241]: "Children of the Sun", musicmulti_24 0 -> 2, before
 * the track's varp and its MIDI_SONG; [318] "Plots and Plans"). The line is
 * held back while the player has the unlock messages switched off (varbit
 * 10078, which content's ~music_unlock honours too). A hidden track unlocks
 * nothing.
 */
static void
music_unlock_row(
    struct ToriRSServerPlayer* player,
    int row_id)
{
    const struct ToriRSServerDbRow* row = ToriRSServer_DbRow(row_id);
    const struct ToriRSServerDbRowColumn* var;
    const struct ToriRSServerDbRowColumn* name;
    int varp;
    int bit;
    int mask;

    assert(row);
    if( music_cell(row, MUSIC_COL_HIDDEN) == 1 )
        return;
    var = ToriRSServer_DbRowColumn(row, MUSIC_COL_VARIABLE);
    if( !var || var->count < 2 )
        return;
    varp = ToriRSServer_MusicVariableVarp(var->values[0].value);
    bit = var->values[1].value;
    if( varp < 0 || bit < 0 || bit >= 32 )
        return;
    mask = (int)(1u << bit);
    if( (ToriRSServer_Varp(player, varp) & mask) != 0 )
        return;
    /* A bit write (see ToriRSServer_MusicEnterRegion): the musicmulti words
     * carry other unlocks. */
    ToriRSServer_VarpPut(player, varp, ToriRSServer_Varp(player, varp) | mask);
    ToriRSServer_WorldMarkVarp(player, varp);
    {
        int const toggle =
            ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT, "varbit_music_unlock_text_toggle");
        char line[160];

        name = ToriRSServer_DbRowColumn(row, MUSIC_COL_DISPLAYNAME);
        if( toggle >= 0 && ToriRSServer_VarbitGet(player, toggle) == 1 )
            return;
        if( !name || name->count < 1 || !name->values[0].text )
            return;
        snprintf(line, sizeof(line), "You have unlocked a new music track: @mes_hl_red@%s",
                 name->values[0].text);
        ToriRSServer_SendMessage(player, line);
    }
}

/* The music row that plays `song`, or -1 for a song that is not a track (147,
 * the silence); its duration in ticks to `duration_out`. */
static int
music_row_for_song(
    int song,
    int* duration_out)
{
    int const count = ToriRSServer_DbRowCount(MUSIC_TABLE);

    for( int i = 0; i < count; i++ )
    {
        const struct ToriRSServerDbRow* row = ToriRSServer_DbRowInTable(MUSIC_TABLE, i);

        if( row && music_cell(row, MUSIC_COL_MIDI) == song )
        {
            *duration_out = music_cell(row, MUSIC_COL_DURATION);
            return row->row_id;
        }
    }
    *duration_out = -1;
    return -1;
}

void
ToriRSServer_MusicPlay(
    struct ToriRSServerPlayer* player,
    int song,
    const int* envelope,
    int source)
{
    struct ToriRSServer* srv = player->world;
    int const varp = music_current_track_varp();
    int duration = -1;
    int const row = music_row_for_song(song, &duration);

    assert(srv);
    assert(song >= 0);
    player->music_track = song;
    player->music_replay_tick = -1;
    /* A script's track on the tick after a jingle owns the music, and nothing
     * comes back when the jingle ends: a house teleport's `poh yanille` and a
     * respawn's `death2`, each with the destination's track the next tick
     * (RSProx index 4498, 4499: 22 of 22; the Colosseum's `you_are_dead` and
     * its lobby, 12 of 12). A track started on any other tick of the jingle
     * is the one that comes back (ToriRSServer_MusicClockTick). */
    if( row >= 0 && source == TORIRSSERVER_TICKLOG_MUSIC_SCRIPT &&
        player->music_jingle_start_tick >= 0 && srv->tick == player->music_jingle_start_tick + 1 )
        player->music_jingle_end_tick = -1;
    if( row >= 0 )
        music_unlock_row(player, row);
    if( row >= 0 && varp >= 0 && ToriRSServer_Varp(player, varp) != row )
    {
        ToriRSServer_WorldSetVarpOn(srv, player, varp, row);
        player->music_end_tick = duration >= 0 ? srv->tick + duration + 1 : -1;
        player->music_end_row = row;
    }
    /* A music area unlocks whole: the track that starts first, then the
     * area's others in table order, each with its line. RSProx index 4562
     * [3863] Island Life, then Anywhere and Monkey Madness; 4429 [921]
     * Karamja's eight; 4448 [1216] the desert's eight. Over the rev 241 and
     * 242 sessions (index 4300 on) 38 area entries unlock every member on
     * the one tick, 6 the rest of an area the recorder partly had, and no
     * member of an area is ever unlocked on a later tick than its first (0
     * of 44). Older revisions unlocked a track at a time (20 such in the
     * sessions before 4300); this is the current rule, which is the cache
     * ours is. */
    if( row >= 0 && music_area(row) >= 0 )
    {
        int rows[MUSIC_AREA_MEMBERS_MAX];
        int const n = music_area_members(music_area(row), rows, MUSIC_AREA_MEMBERS_MAX);

        for( int i = 0; i < n; i++ )
            if( rows[i] != row )
                music_unlock_row(player, rows[i]);
    }
    {
        /* A track with a secondary arrangement goes out as both, the second
         * held for a MIDI_SWAP (RSProx index 4408 [318]: Plots and Plans, 774,
         * over A Matter of Intrigue, 810). */
        static const int k_default_fades[4] = { 0, 60, 60, 0 };
        const int* fades = envelope ? envelope : k_default_fades;
        const struct ToriRSServerDbRow* track = row >= 0 ? ToriRSServer_DbRow(row) : NULL;
        int const second_row = track ? music_cell(track, MUSIC_COL_SECONDARY) : -1;
        const struct ToriRSServerDbRow* second = second_row >= 0 ? ToriRSServer_DbRow(second_row) : NULL;

        if( second && music_cell(second, MUSIC_COL_MIDI) >= 0 )
            ToriRSServer_SendMidiSongWithSecondary(player, song, music_cell(second, MUSIC_COL_MIDI),
                                                   fades[0], fades[1], fades[2], fades[3]);
        else
            ToriRSServer_SendMidiSongEnvelope(player, song, fades[0], fades[1], fades[2], fades[3]);
    }
    ToriRSServer_TicklogMusic(srv, player, song, source);
    if( row >= 0 )
        ToriRSServer_SendRunClientscript(player, MUSIC_NOW_PLAYING_SCRIPT, NULL, 0);
}

void
ToriRSServer_MusicClockTick(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    int const varp = music_current_track_varp();

    if( varp < 0 )
        return;
    if( player->music_end_tick >= 0 && srv->tick >= player->music_end_tick )
    {
        int const row = player->music_end_row;

        player->music_end_tick = -1;
        if( ToriRSServer_Varp(player, varp) == row )
        {
            ToriRSServer_WorldSetVarpOn(srv, player, varp, -1);
            player->music_track = MUSIC_SILENCE_SONG;
            ToriRSServer_SendMidiSongEnvelope(player, MUSIC_SILENCE_SONG, 0, 20, 0, 0);
            ToriRSServer_TicklogMusic(srv, player, MUSIC_SILENCE_SONG,
                                      TORIRSSERVER_TICKLOG_MUSIC_CLOCK);
            player->music_replay_tick = srv->tick + 2;
            player->music_replay_row = row;
        }
    }
    if( player->music_replay_tick >= 0 && srv->tick >= player->music_replay_tick )
    {
        const struct ToriRSServerDbRow* row = ToriRSServer_DbRow(player->music_replay_row);
        static const int k_no_fades[4] = { 0, 0, 0, 0 };

        player->music_replay_tick = -1;
        assert(row);
        if( ToriRSServer_Varp(player, varp) == -1 )
        {
            /* An area's track hands over to another of the area's. */
            int const area = music_cell(row, MUSIC_COL_AREA);
            int const next = area >= 0 ? music_area_pick(player, area, row->row_id) : -1;
            const struct ToriRSServerDbRow* play = next >= 0 ? ToriRSServer_DbRow(next) : row;

            ToriRSServer_MusicPlay(player, music_cell(play, MUSIC_COL_MIDI), k_no_fades,
                                   TORIRSSERVER_TICKLOG_MUSIC_CLOCK);
        }
    }
    if( player->music_jingle_prev_end_tick >= 0 && srv->tick >= player->music_jingle_prev_end_tick )
    {
        /* The earlier jingle's end: the tab's track back, cut, as at any
         * jingle's end, the later jingle's comeback still to come. */
        int const tab = ToriRSServer_Varp(player, varp);
        const struct ToriRSServerDbRow* row = tab >= 0 ? ToriRSServer_DbRow(tab) : NULL;
        static const int k_cut[4] = { 0, 0, 0, 0 };

        player->music_jingle_prev_end_tick = -1;
        if( row )
            ToriRSServer_MusicPlay(player, music_cell(row, MUSIC_COL_MIDI), k_cut,
                                   TORIRSSERVER_TICKLOG_MUSIC_CLOCK);
    }
    if( player->music_jingle_end_tick >= 0 && srv->tick >= player->music_jingle_end_tick )
    {
        int const tab = ToriRSServer_Varp(player, varp);
        const struct ToriRSServerDbRow* row = tab >= 0 ? ToriRSServer_DbRow(tab) : NULL;
        static const int k_cut[4] = { 0, 0, 0, 0 };

        player->music_jingle_end_tick = -1;
        if( row )
            ToriRSServer_MusicPlay(player, music_cell(row, MUSIC_COL_MIDI), k_cut,
                                   TORIRSSERVER_TICKLOG_MUSIC_CLOCK);
        else
            /* Nothing to bring back: the tab's label alone is redrawn (RSProx
             * index 4562 [3862], 22 ticks after the chapter jingle of [3840],
             * the tab emptied by the scene before it; 1 of 1). */
            ToriRSServer_SendRunClientscript(player, MUSIC_NOW_PLAYING_SCRIPT, NULL, 0);
    }
}

/*
 * A jingle: the music silenced, then the jingle, on the same tick, every time.
 * RSProx, every transcript cached on 2026-12-13: 11,600 of 11,600 MIDI_JINGLEs
 * come straight after MIDI_SONG 147 (silence) with fades 0/0/0/0 -- two
 * jingles on one tick each get their own (index 1095, jingles 254 and 256),
 * and a script's own faded silence earlier on the tick (fade-out 50, 32 times)
 * is followed by this one regardless. Index 4753 [950] (Giants' Foundry's
 * gf_perfect_sword_jingle) and [960] (advance smithing2) are two of them.
 *
 * When it ends, the track the music tab names THEN comes
 * back from the top, cut (fades 0/0/0/0), whatever silenced it for the jingle.
 * RSProx index 4368: Doric's two jingles at [221] (5,869 ms) and [225]
 * (5,908 ms), song 54 cut at [230] and [235]; the fortress's 35,050 ms jingle
 * at [723], Knightmare cut at [781]; the completion's 6,325 ms at [861], song
 * 15 cut at [871]. The delay is the length in whole ticks, rounded down (3 of
 * 4; [225] came a tick later). A second jingle before the first ends leaves
 * the first's comeback in place and adds its own (Doric's [230] and [235];
 * 4646 [5303] and [5311]); two are tracked.
 *
 * The tab is read at the END, not at the start. A track that starts under the
 * jingle is the one that comes back: over the 816 transcripts cached on
 * 2026-11-14, 38 of 40 jingles with a new track inside them (a magic carpet's
 * 76 ticks crossing the desert, a teleport's landing, Monkey Madness I's
 * "Suspicious" five ticks into the "meanwhile" jingle and again at its end,
 * 4562 [3694] -> [3700]) re-send the new track, cut, on the end tick; a tab
 * naming nothing at the start and a track at the end sends that track (4563
 * [5172] -> [5194], 4565 [1614] -> [1636]). A tab naming nothing at the end
 * (varp -1, a script track with no music row) brings nothing back. The one
 * exception is ToriRSServer_MusicPlay's: a script's track on the tick after
 * the jingle.
 */
void
ToriRSServer_MusicJingle(
    struct ToriRSServerPlayer* player,
    int id,
    int length_ms)
{
    struct ToriRSServer* srv = player->world;
    static const int k_cut[4] = { 0, 0, 0, 0 };

    assert(srv);
    assert(id >= 0);
    assert(length_ms >= 0);
    ToriRSServer_MusicPlay(player, MUSIC_SILENCE_SONG, k_cut, TORIRSSERVER_TICKLOG_MUSIC_SCRIPT);
    ToriRSServer_SendMidiJingle(player, id, length_ms);
    ToriRSServer_TicklogJingle(srv, player, id, length_ms);
    /* A jingle still running keeps its own comeback (Doric's [230] under the
     * jingle of [225], 4368; the ending's at [5303] under the completion's of
     * [5301], 4646). */
    if( player->music_jingle_end_tick > srv->tick )
        player->music_jingle_prev_end_tick = player->music_jingle_end_tick;
    player->music_jingle_start_tick = -1;
    player->music_jingle_end_tick = -1;
    if( music_current_track_varp() < 0 )
        return;
    player->music_jingle_start_tick = srv->tick;
    player->music_jingle_end_tick = srv->tick + length_ms / 600;
}

static void music_enter_track(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerMusicRegion* track);

void
ToriRSServer_MusicEnterRegion(
    struct ToriRSServerPlayer* player,
    int map_x,
    int map_z)
{
    const struct ToriRSServerMusicRegion* track = ToriRSServer_MusicForRegion((map_x << 8) | map_z);

    /* A region with no music leaves the current track playing. */
    if( track )
        music_enter_track(player, track);
}

void
ToriRSServer_MusicEnterTile(
    struct ToriRSServerPlayer* player,
    int x,
    int z,
    int level)
{
    const struct ToriRSServerMusicRegion* track = ToriRSServer_MusicForTile(x, z, level);

    /* A square with no music leaves the current track playing. */
    if( track )
        music_enter_track(player, track);
}

/*
 * The song a region track stands for, for this player: the track's music area
 * is what plays (`music_area_pick`). A track of the area already going --
 * `current`, a song or -1 -- goes on: walking Varrock's streets re-sends the
 * one track at every square, 329 times over the rev 241 recordings and never
 * another. Walking in from anywhere else picks one of the area's at random.
 */
static int
music_song_for_track(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerMusicRegion* track,
    int current)
{
    int duration;
    int area;

    assert(player);
    assert(track);
    area = music_area(music_row_for_song(track->song, &duration));
    if( area < 0 )
        return track->song;
    {
        int const playing = current >= 0 ? music_row_for_song(current, &duration) : -1;
        int pick;

        if( playing >= 0 && music_area(playing) == area )
            return current;
        pick = music_area_pick(player, area, -1);
        return pick >= 0 ? music_cell(ToriRSServer_DbRow(pick), MUSIC_COL_MIDI) : track->song;
    }
}

static void
music_enter_track(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerMusicRegion* track)
{
    int song;

    assert(track);

    /* Held by a script that owns the music for now (`midi_hold`): the track is
     * not started and not latched, so the script's own `midi_song` -- or the
     * next square crossed after the hold -- decides what plays. */
    if( player->world && player->world->tick < player->music_hold_until )
        return;

    /*
     * The unlock and its line are ToriRSServer_MusicPlay's, for whatever track
     * actually starts (`music_unlock_row`). This used to unlock the square's
     * own track before anything played, which for an area is a track the
     * player may not hear at all.
     */
    song = music_song_for_track(player, track, player->music_track);
    player->music_region_song = song;
    if( player->music_track != song )
    {
        /* As Jagex sends a region's track: the old one fades out over 60
         * cycles, the new one starts after 60 at full gain -- fadeoutdelay 0,
         * fadeoutspeed 60, fadeindelay 60, fadeinspeed 0 on every region
         * change in RSProx index 4368 (9 of 9), 4367, 4363, 4336 and 4289;
         * 0/30/0/30 is in none of them. The tab's label is
         * `music_current_track` and clientscript 3932, which
         * ToriRSServer_MusicPlay sends (rev 237+; no IF_SETTEXT). */
        static const int k_region_fades[4] = { 0, 60, 60, 0 };

        ToriRSServer_MusicPlay(player, song, k_region_fades, TORIRSSERVER_TICKLOG_MUSIC_REGION);
    }
}

/*
 * `midi_song_here`: a scene that silenced the music and emptied the tab hands
 * it back. The track of where the player stands starts on this tick, cut, as
 * Jagex sends it when the last card of a Monkey Madness I scene is shut:
 *
 *   4563 [5182]  the tab -1 -> Find My Way, MIDI_SONG 312 0/0/0/0   (the
 *                dungeon the scene was started in)
 *   4565 [1626]  the tab -1 -> Anywhere, MIDI_SONG 305 0/0/0/0      (the atoll
 *                the scene was started on, and the track it was playing)
 *   4562 [3863]  the tab -1 -> Island Life, MIDI_SONG 306 0/0/0/0, then
 *                MIDI_SONG 306 0/60/60/0: the scene started on Crash Island
 *                (Marooned) and ended on the atoll, so the region's own send
 *                for the new area follows the cut one.
 *
 * So the track is the one the region last chose while the player is still in
 * its area (2 of 2), a pick of the new area otherwise, and the second send
 * goes out exactly when the region's choice moves. A hold is released: the
 * script is done with the music.
 */
void
ToriRSServer_MusicPlayHere(struct ToriRSServerPlayer* player)
{
    static const int k_cut[4] = { 0, 0, 0, 0 };
    static const int k_region_fades[4] = { 0, 60, 60, 0 };
    const struct ToriRSServerMusicRegion* track;
    int x;
    int z;
    int level;
    int song;

    assert(player);
    assert(player->world);
    player->music_hold_until = -1;
    ToriRSServer_RegionTileFor(player, &x, &z, &level);
    track = ToriRSServer_MusicForTile(x, z, level);
    if( !track )
        return;
    song = music_song_for_track(player, track, player->music_region_song);
    ToriRSServer_MusicPlay(player, song, k_cut, TORIRSSERVER_TICKLOG_MUSIC_SCRIPT);
    if( player->music_region_song != song )
    {
        player->music_region_song = song;
        ToriRSServer_MusicPlay(player, song, k_region_fades, TORIRSSERVER_TICKLOG_MUSIC_REGION);
    }
}

/**
 * The zone family's producer — `NetworkPlayer.updateMap`, triage §9 step 5c.
 *
 * Two latches, two granularities, four `snprintf`s' worth of dispatch. The
 * counts say 806 uses and hide a split: 427 of them (`zone`, `zoneexit`) key off
 * the 8-tile zone **including the level**, and 379 (`mapzone`, `mapzoneexit`)
 * key off the 64-tile map square with the level forced to 0. Re-measured against
 * the reference this stage: every one of the 427 has a five-part subject and
 * every one of the 379 has a three-part one beginning `0_`.
 *
 * So the two are not the same latch at a different scale. Climbing a ladder
 * without moving re-enters a *zone* and does not re-enter a *map square*, and a
 * single latch cannot express that whichever granularity it is kept at. The
 * ZoneMap (§3.17) is irrelevant to the 379 — nothing here consults it.
 *
 * Ordering is the reference's, and it is observable: map square before zone, and
 * within each, exit before enter. A teleport across both boundaries fires all
 * four in one tick with no special case.
 *
 * Nothing is *run* here. See `ToriRSServer_ScriptsQueueTriggerAt` for why phase 10
 * cannot be the execution site.
 */
/*
 * The multi-combat icon. Jagex sets varbit 4605 `multiway_indicator` as the
 * player crosses into and out of multi-way ground (RSProx 3299: 1 on entering
 * the Inferno and on every multi zone of Mor Ul Rek and the world after it;
 * 183, 193, 199, 2111: 1 on landing in the arena). Nothing here sent it, so
 * the icon never showed anywhere.
 *
 * The answer is the one combat already gives (ToriRSServer_TileMultiway,
 * shared with SS_OP_MAP_MULTIWAY): the zone set, or for a map instance its
 * template square's entry in maps/instance_singleway.csv.
 * The icon says what the multi-combat rule will do to the player, so it must
 * not disagree with the rule. Zones are 8x8, so the zone latch is the place.
 */
static void
world_sync_multiway_indicator(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    int const id = ToriRSServer_Ids()->varbit_multiway_indicator;
    int multi;

    if( id < 0 )
        return;
    multi = ToriRSServer_TileMultiway(player->x, player->z, player->level);
    if( ToriRSServer_VarbitGet(player, id) != multi )
        ToriRSServer_VarbitSetOn(srv, player, id, multi);
}

/* The music area the player's (template) tile and plane are in, or -1. */
static int
music_area_here(struct ToriRSServerPlayer* player)
{
    int x;
    int z;
    int level;

    ToriRSServer_RegionTileFor(player, &x, &z, &level);
    return ToriRSServer_MusicAreaAt(x, z, level);
}

/* The region track for where the player stands: its music area's, else its
 * (template) square's. */
static void
music_enter_here(struct ToriRSServerPlayer* player)
{
    int x;
    int z;
    int level;

    ToriRSServer_RegionTileFor(player, &x, &z, &level);
    ToriRSServer_MusicEnterTile(player, x, z, level);
}

static void
ToriRSServer_WorldUpdateMap(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    int mx = player->x >> 6;
    int mz = player->z >> 6;
    int zx = player->x >> 3;
    int zz = player->z >> 3;

    if( player->last_map_x != mx || player->last_map_z != mz )
    {
        if( player->last_map_x >= 0 )
            ToriRSServer_ScriptsQueueTriggerAt(srv, SS_TRIGGER_MAPZONEEXIT, 0,
                                             player->last_map_x << 6, player->last_map_z << 6);
        ToriRSServer_ScriptsQueueTriggerAt(srv, SS_TRIGGER_MAPZONE, 0, player->x, player->z);
        player->last_map_x = mx;
        player->last_map_z = mz;
        /* The map square is the granularity music is keyed at (a music area
         * inside one has its own latch below), which is why this hangs off the
         * mapzone latch rather than the zone one.
         *
         * The latch is the *destination* square (mx, mz) and the lookup is not:
         * inside an instance the player's own square is out past the edge of
         * the real map and describes nothing, so the track is resolved through
         * the square the instance was copied from. See
         * `ToriRSServer_RegionSquareFor`. */
        {
            int music_x;
            int music_z;

            ToriRSServer_RegionSquareFor(player, &music_x, &music_z);
            player->music_area_plus1 = music_area_here(player) + 1;
            /* A square entered while a script holds the player in a delay
             * starts its track on the tick the delay ends: RSProx index 4427's
             * boat lands at C+3 and Gill Bill plays at C+5 ([1811] -> [1813],
             * [1988] -> [1990], [2242] -> [2244]), the scene's p_delay over.
             * Over the rev 241 transcripts 4300..4429, a player busy at the
             * jump and released later hears the track on the release tick
             * 153 of 178 times; a player free at the jump, on the jump's tick
             * 329 of 347. */
            if( player_delayed(srv, player) )
                player->music_region_pending = 1;
            else
                music_enter_here(player);
            /* The bed is keyed at the same granularity, through the same
             * instance-aware square, for the same reason. */
            ToriRSServer_AmbientEnterRegion(player, music_x, music_z);
        }
    }
    else if( player->music_area_plus1 != music_area_here(player) + 1 )
    {
        /* Into or out of a music area inside the square: the same latch, at
         * the area's edge (the Forsaken Tower's door, RSProx index 4424 [574]). */
        player->music_area_plus1 = music_area_here(player) + 1;
        if( player_delayed(srv, player) )
            player->music_region_pending = 1;
        else
            music_enter_here(player);
    }
    else if( player->music_region_pending && !player_delayed(srv, player) )
    {
        music_enter_here(player);
    }
    if( !player_delayed(srv, player) )
        player->music_region_pending = 0;

    if( player->last_zone_level != player->level || player->last_zone_x != zx ||
        player->last_zone_z != zz )
    {
        if( player->last_zone_level >= 0 )
            ToriRSServer_ScriptsQueueTriggerAt(srv, SS_TRIGGER_ZONEEXIT, player->last_zone_level,
                                             player->last_zone_x << 3, player->last_zone_z << 3);
        ToriRSServer_ScriptsQueueTriggerAt(srv, SS_TRIGGER_ZONE, player->level, player->x, player->z);
        player->last_zone_level = player->level;
        player->last_zone_x = zx;
        player->last_zone_z = zz;
        world_sync_multiway_indicator(srv, player);
    }

    /*
     * `SetMultiway` is the other half of the reference's zone branch and is
     * deliberately absent: it is driven by `World.gameMap.isMulti(zone)`, and
     * this tree has no multi-way map data to read. Adding a flag with nothing
     * behind it would be a wire packet asserting something nobody computed.
     */
}

/** 10. Everything the tick has to say, in the order the client expects it. */
static void
phase_client_out(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;

    ToriRSServer_WorldSetActive(srv, player);

    /* A remote view has a different scene origin from every authoritative
     * entity and zone packet below. Sending even one would address the wrong
     * tile (and PLAYER_INFO would try to place the local actor outside the
     * temporary scene), so the view gets only a tick boundary until content or
     * the fail-safe ends it. */
    if( player->remote_view_active )
    {
        if( srv->tick < player->remote_view_until )
        {
            ToriRSServer_SendTickEnd(player);
            return;
        }
        ToriRSServer_WorldRemoteViewEnd(player);
    }

    /* "// - map update", the first thing `World.processClientsOut` does for a
     * player and the first thing done here. It only enqueues, so it is ahead of
     * every encoder below rather than entangled with them. */
    ToriRSServer_WorldUpdateMap(player);
    ToriRSServer_MusicClockTick(player);

    /*
     * The instance under this player is not the one its scene was copied from.
     *
     * `maybe_rebuild` cannot see this: it fires when the scene *window* moves,
     * and re-entering an instance does not move it — the allocator hands back
     * the same handle at the same square, so the coordinates are identical.
     * Without this the second `::zuk` plays against the first run's arena:
     * server collision and client scenery both still carry the crumbled walls
     * and the morphed-away roof, and the ledge behind them is exposed
     * (docs/ORANGE_WEDGE.md §18). The generation is pool-wide and bumped by
     * every build, so "same place, new map" is exactly what it detects.
     *
     * This player's own scene window is rebuilt here too, not just the
     * client's: it is a copy of the same descriptors and is equally stale.
     */
    {
        int instance_handle = ToriRSServer_MapInstanceFind(player->x, player->z);
        int instance_gen =
            instance_handle ? ToriRSServer_MapInstanceGeneration(instance_handle) : 0;

        if( getenv("TORIRS_GEN_PROBE") && instance_handle )
            fprintf(stderr, "  PROBE gen h=%d inst=%d scene=%d pending=%d\n", instance_handle,
                    instance_gen, player->scene_instance_generation, player->rebuild_pending);
        if( instance_gen != player->scene_instance_generation )
        {
            /*
             * Skip when a rebuild is already owed this tick (teleport in moved
             * the window and maybe_rebuild has run) — rebuilding the server
             * scene twice in one tick is wasted work, not a bug.
             *
             * BUT THE GENERATION IS ONLY CONSUMED BY A REBUILD THAT HAPPENED.
             * It used to be stamped either way, on the assumption that a
             * pending rebuild would cover this one. It does not when the window
             * has not MOVED: re-entering an activity gets the same handle at
             * the same base, so `maybe_rebuild` sees nothing to re-centre and
             * the owed rebuild is the client's, not the server's collision
             * copy. Stamping the generation there marked a scene as current
             * that had never been read from the new square.
             *
             * Measured on the Theatre: `::tob 2` refills reservation 1's zones
             * from m51_69 and the teleport sets `rebuild_pending`, so this
             * branch skipped and recorded the generation — and the server's
             * scene stayed the previous room's copy of m49_68 for the rest of
             * the run. Every `loc_find` in the Bloat room then answered about
             * Xarpus's square, which is why its central tank read as absent.
             *
             * Leaving it unconsumed costs at most one extra rebuild on the next
             * tick, which is the outcome the skip was protecting against in the
             * first place.
             */
            /*
             * The SERVER's copy is rebuilt unconditionally; only the client's
             * paperwork is conditional. The two were one branch, and they are
             * not the same thing: `rebuild_pending` says the CLIENT is owed a
             * REBUILD packet, while this is about the server's own collision
             * and loc arrays being a copy of the square the player is standing
             * in. Skipping the rebuild because the client already owed one left
             * the server reading the previous occupant of the same
             * reservation — forever, since the flag is set again every tick the
             * player is behind the scene barrier.
             *
             * Locs, occupancy and the npc roster are folded into the window
             * build itself — see world_window_scene_build. A first build
             * upgrades this player from the root binding, so refresh.
             */
            world_player_scene_build(srv, player);
            ToriRSServer_WorldSetActive(srv, player);
            player->scene_instance_generation = instance_gen;
            if( !player->rebuild_pending )
            {
                ToriRSServer_ZonePlayerReset(player);
                player->rebuild_pending = 1;
                player->place_dirty = 1;
            }
        }
    }

    /* A rebuild has to reach the client before the placement that depends on
     * it. Revision 239 replaces its WorldView asynchronously and explicitly
     * acknowledges that replacement with MAP_BUILD_COMPLETE. Do not merely
     * put dependent packets later in the same socket stream: stateful zone
     * changes can be replayed after a slow load, but LOC_ANIM and projectiles
     * are tick events and are discarded by phase_cleanup. Pause the player at
     * this barrier so its scripts cannot create either until the new scene is
     * real. */
    /*
     * The tick's world updates are one PACKET_GROUP, in Jagex's order (RSProx
     * index 4257 [8752], [11417] rev 239; 4378 [92], [97] rev 241): the root
     * selected with the plane the player is now on, then the rebuild, then
     * WORLDENTITY_INFO, PLAYER_INFO, NPC_INFO and the zone updates. The
     * client holds its frame until the group is in, so a rebuild and the
     * placement that depends on it apply together. (The login's own rebuild
     * is outside: it carries the GPI init and precedes the first selection.)
     */
    ToriRSServer_PacketGroupBegin(player);
    ToriRSServer_SendSetActiveWorld(player);
    if( player->rebuild_pending )
    {
        ToriRSServer_SendRebuild(player);
        player->rebuild_pending = 0;
        /* Instance scenes are assembled at runtime and are the path where
         * content immediately follows a teleport with cutscene zone events.
         * Normal edge rebuilds carry no such ephemeral transition in this
         * server and retain their existing continuous-walk behavior.
         *
         * A VESSEL DECK IS NOT THAT PATH (docs/sailing_coverage.csv SAIL-37).
         * Boarding is a map-instance teleport like any other, so this barrier
         * used to arm on it — and `phase_players` skips every player holding
         * it, so a player who boarded took no step, ran no queue, resumed no
         * script and swung at nothing until MAP_BUILD_COMPLETE came back. A
         * boarding carries no cutscene zone events to protect, the deck the
         * client actually renders arrives on the world-entity path
         * (REBUILD_WORLDENTITY inside the hull's own view, which has its own
         * lifecycle and its own acknowledgement), and freezing the helmsman
         * of a moving hull is worse than any race this guards. */
        /* Not for a detached player: no client will acknowledge the scene,
         * and the barrier would freeze it until one came back. */
        if( srv->wire && srv->wire->revision >= 239 && !player->detached &&
            ToriRSServer_MapInstanceFind(player->x, player->z) != 0 &&
            !ToriRSServer_VesselAtTile(srv, player->x, player->z) &&
            (player->x != player->v5_last_x || player->z != player->v5_last_z ||
             player->level != player->v5_last_level) )
        {
            player->rebuild_scene_pending = 1;
            if( srv->verbose )
                fprintf(stderr,
                        "torirsserver: rebuilt scene barrier armed; waiting for "
                        "MAP_BUILD_COMPLETE\n");
            /* The new WorldView cannot finish without the local placement
             * that follows REBUILD_REGION. This is the same indivisible
             * rebuild/GPI prefix used at login; only zone mutations and
             * scripts belong behind the acknowledgement. NPC_INFO belongs
             * beside it so the replacement view starts from one coherent
             * entity snapshot, and TICK_END closes that packet group. */
            ToriRSServer_SendPlayerInfo(player);
            ToriRSServer_SendNpcInfo(player);
            /* The copy's zones go out with it, on the move's own tick: RSProx
             * index 4367 [459] sends the copy's door and cave locs in the
             * rebuild's tick, after the player's placement, with no
             * acknowledgement between (Goblin Diplomacy's fitting; Misthalin
             * Mystery's and Plague City's copies the same). They are stateful,
             * which is the half of the comment above that may go ahead of the
             * acknowledgement; our client runs them behind the rebuild's own
             * load on its serial queue. Held to the ack they arrived a tick
             * late. Scripts stay held, so no tick event of the new scene is
             * made before it is real. */
            ToriRSServer_ZoneUpdatePlayer(player);
            ToriRSServer_PacketGroupEnd(player);
            ToriRSServer_SendTickEnd(player);
            player->rebuild_prefix_tick = srv->tick;
            return;
        }
        /* Doors. REBUILD_NORMAL rebuilds the client's scene from the cache,
         * which puts every opened door back the way the map square has it. The
         * loop that re-sent them used to live here, walking the scene's own
         * changed list — which the rebuild had just freed, so it re-sent
         * nothing. `ToriRSServer_ZonePlayerReset` (in `maybe_rebuild`, and in
         * `climb`) marks every zone unloaded instead, and the zone flush below
         * re-states each one from the ZoneMap. */
        /* Keep move_count: walk/run bits are world-absolute and stay valid
         * after App_WorldRebuildShift. Clearing them + place_dirty used to
         * force a mid-walk tile-centre snap. */
    }

    /*
     * Sailing (docs/SAILING_PLAN.md S2). After the root selection because the
     * update records address the ROOT view's entity list positionally, and
     * before PLAYER_INFO because a spawn here is what makes the boat's view
     * live — the deck rebuild it sandwiches would otherwise name a view the
     * client asserts does not exist. The call re-selects the root on its way
     * out, so everything below is root-addressed as it always was.
     */
    ToriRSServer_SendWorldEntityInfo(player);
    ToriRSServer_SendPlayerInfo(player);
    ToriRSServer_SendNpcInfo(player);

    /* Zone updates go here, between the entity streams and the containers,
     * because that is where the reference puts `updateZones()` — and because a
     * zone packet naming a tile is only meaningful once the client has been
     * placed by the stream above it. */
    ToriRSServer_ZoneUpdatePlayer(player);
    ToriRSServer_PacketGroupEnd(player);

    /* After the containers would have changed but before they are flushed:
     * weight is a function of what is in them, and the orb should not lag a
     * tick behind the item that changed it. */
    run_energy_flush(srv);

    /* Content refreshes the bonus screen on equip/unequip directly, so no
     * engine-driven repaint is needed here any more. */
    (void)player->worn_dirty;

    /*
     * Every bound container, in one loop.
     *
     * This was two hardcoded `ToriRSServer_SendInvPartial` calls naming the
     * backpack and the worn set, which is why a fourth container could be
     * written but never reached the client. The loop picks partial or full from
     * the row's slot count, not from which container it is: 304 of the cache's
     * 1,026 invs are past the 32 slots UPDATE_INV_PARTIAL's mask can address.
     * The flush cleans what it sends, so what it was handed is kept first.
     */
    player->sent_inv_dirty = player->inv_dirty;
    player->sent_worn_dirty = player->worn_dirty;
    ToriRSServer_ContainerFlush(player);

    /* Varps are NOT sent from here. `ToriRSServer_WorldMarkVarp` puts each one on
     * the wire at the point of the write, which is where the reference puts it
     * and the only place that preserves a script's own ordering against
     * `if_opensub` — see its comment for the panel that proved it. */

    ToriRSServer_BankFlush(srv);

    /* Stats. UPDATE_STAT carries the boosted level as well as the base one, and
     * the boosted hitpoints level is what the health orb draws — so every hit
     * taken has to reach the client here, not only every level gained. */
    for( int stat = 0; stat < TORIRSSERVER_STAT_COUNT; stat++ )
    {
        if( (player->stat_dirty & (1u << stat)) == 0 )
            continue;
        ToriRSServer_SendStat(
            player,
            stat,
            player->stat_level[stat],
            player->stat_xp_tenths[stat] / 10,
            player->stat_boosted[stat]);
    }

    if( player->clear_map_flag )
        ToriRSServer_SendUnsetMapFlag(player);

    ToriRSServer_SendTickEnd(player);
}

static void
phase_clients_out(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;

    /* Shared (world-scoped) containers first, so a shop bought from or sold
     * to this tick reaches every listener's outgoing batch before that
     * player's own phase_client_out closes it with a tick-end. A player's own
     * containers are still flushed from inside phase_client_out, unchanged —
     * this is the sibling pass for rows no single player owns. */
    ToriRSServer_ContainerFlushWorld(srv);

    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        if( player->login_scene_pending || player->rebuild_scene_pending )
            continue;
        phase_client_out(player);
    }
}

/*
 * Whether a scene barrier holds this player's tick state for later. The login
 * barrier always does: nothing of the tick has gone out. A rebuild barrier
 * does on every tick but the one that armed it -- that tick's PLAYER_INFO went
 * out in the rebuild prefix (maybe_rebuild), so its masks and placement are
 * spent like any other tick's.
 */
static int
cleanup_held(const struct ToriRSServer* srv, const struct ToriRSServerPlayer* player)
{
    if( player->login_scene_pending )
        return 1;
    return player->rebuild_scene_pending && player->rebuild_prefix_tick != srv->tick;
}

/** 11. Drop everything that described only this tick. */
static void
phase_cleanup_player(struct ToriRSServerPlayer* player)
{
    player->sent_masks = player->masks;
    /*
     * What phase_client_out flushes at its END is kept on the tick a rebuild
     * barrier is armed. That tick's client-out stops after the rebuild prefix
     * (PLAYER_INFO, NPC_INFO, the zones: maybe_rebuild's early return), so the
     * backpack, the worn set, the stats and the map-flag clear it would have
     * sent are still owed, and the barrier's own held ticks skip this cleanup
     * until MAP_BUILD_COMPLETE lets the next client-out send them. Cleared
     * here, they were lost: a POH room bought with coins left the client
     * showing the coins the server had taken (makeover_tour's house.free,
     * `Your new Bedroom is ready.` and no UPDATE_INV for the 10000 coins, the
     * save holding 89000 and the client 99000).
     */
    if( !player->rebuild_scene_pending )
    {
        player->stat_dirty = 0;
        player->inv_dirty = 0;
        player->worn_dirty = 0;
        player->clear_map_flag = 0;
    }
    /* One social packet per tick, spent by whichever of the six arrived first.
     * The reference clears it in `resetEntity`, which is this phase. */
    player->social_protect = 0;

    /* A square or angle faced on a tick with no step is the way the player
     * now stands (a step this tick already set `orientation`). Read before the
     * masks go, which are the only record of which face went out. */
    if( player->steps_taken == 0 )
    {
        if( player->masks & TORIRSSERVER_PMASK_FACE_ANGLE )
            player->orientation = player->face_angle;
        else if( player->masks & TORIRSSERVER_PMASK_FACE_COORD )
        {
            int const dx = player->face_x - ToriRSServer_CoordFine(player->x, 1);
            int const dz = player->face_z - ToriRSServer_CoordFine(player->z, 1);

            if( dx != 0 || dz != 0 )
                player->orientation = angle_toward((double)dx, (double)dz);
        }
    }

    /* Extended info describes one tick only. Clearing it here rather than
     * inside the encoder means a field set after PLAYER_INFO was written still
     * survives to the next tick instead of being silently dropped.
     *
     * `anim_id` goes with the mask, not with the entity. It is the incumbent
     * the priority gate compares against (ToriRSServer_AnimPlayNpc), and an
     * incumbent that outlives its tick is one that keeps refusing lower-priority
     * animations forever — a goblin that lands one attack would never flinch
     * again. The reference clears it in the same reset, for the same reason. */
    player->masks = 0;
    /* With the masks, and for exactly the same reason: the hitmark list
     * describes one tick, and every recipient's PLAYER_INFO has to have been
     * written before it is dropped. Clearing it anywhere earlier — inside the
     * encoder, say — is what would make a second observer see no splats. */
    player->hitmark_count = 0;
    player->anim_id = -1;
    player->anim_delay = 0;
    /* With the masks, and for the same reason: an absolute placement describes
     * one tick, and every recipient's PLAYER_INFO has to have been written
     * before it is dropped. ToriRSServer_SendPlayerInfo used to clear it. */
    player->place_dirty = 0;
    /* With it: `tele_glide` qualifies one placement. Left set, the *next*
     * teleport — a ladder, a lodestone — would ask the client to walk there,
     * and observers would be handed last tick's steps for it. */
    player->tele_glide = 0;
    player->tele_glide_step_count = 0;
    /*
     * `move_dirs`/`move_count` are NOT cleared here, and must not be: they are
     * read by every *other* player's PLAYER_INFO in phase 10, and phase 5 rewrites
     * them from scratch for whoever moves next tick. Clearing them here would be
     * harmless with one player and would delete the steps the observers still
     * need with two — the same class of bug as clearing `masks` inside the
     * encoder.
     */
}

void
ToriRSServer_WorldPublish(struct ToriRSServer* srv)
{
    assert(srv);
    struct ToriRSServerPlayer* caller = srv->active_player;
    struct ToriRSServerPlayer* player;
    phase_info(srv);
    phase_clients_out(srv);
    /* No actor movement, scripts, respawn/death timers or world tick. Only
     * clear the player masks that have just been sent. NPC cleanup belongs
     * to the next actual tick; it also advances death timers. */
    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
        if( !cleanup_held(srv, player) )
            phase_cleanup_player(player);
    ToriRSServer_WorldSetActive(srv, caller);
}

static void
phase_cleanup(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;

    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        if( cleanup_held(srv, player) )
            continue;
        phase_cleanup_player(player);
    }

    for( int i = 0; i < srv->npc_slot_max; i++ )
    {
        /* Before the masks go: what this tick's facing blocks leave an add
         * to restate later. */
        ToriRSServer_NpcFaceAddLatch(&srv->npcs[i]);
        if( srv->npcs[i].masks & TORIRSSERVER_NMASK_FACE_COORD )
            srv->npcs[i].face_coord_standing = 1;
        else if( srv->npcs[i].masks & TORIRSSERVER_NMASK_FACE_ENTITY )
            srv->npcs[i].face_coord_standing = 0;
        /* A scripted reset is the tick's, wherever in it the script ran (an
         * `[ai_queue]` runs before the npc turn's bracket): `npc_face_settle`
         * has read it by now. */
        srv->npcs[i].face_reset_forced = 0;
        srv->npcs[i].masks = 0;
        srv->npcs[i].face_entity_instant = 0;
        /* With the masks — see the player's copy of this line. */
        srv->npcs[i].hitmark_count = 0;
        /* LostCity `Npc.processMovement`: `lastMovement = currentTick + 1`
         * whenever the tile changed. Recorded here, off the tick's final
         * `step_dir`, so every mover feeds it. Read by `npc_arrivedelay`. */
        if( srv->npcs[i].step_dir >= 0 )
            srv->npcs[i].last_movement = srv->tick + 1;
        srv->npcs[i].step_dir = -1;
        srv->npcs[i].step_crawl = 0;
        srv->npcs[i].run_dir = -1;
        /* With the masks, and for the same reason: a teleport describes one
         * tick, and every recipient's NPC_INFO has to have been written before
         * it is dropped. See `ToriRSServerNpc.tele`. */
        srv->npcs[i].tele = 0;
        srv->npcs[i].tele_slide = 0;
        srv->npcs[i].anim_id = -1;
        srv->npcs[i].anim_delay = 0;
        /*
         * A DEATH SHOWN IS A DEATH OWED.
         *
         * A script that plays an npc's own death seq on a living npc has one
         * tick to make it dead — hitpoints to zero, or a real death armed. If
         * it is still standing on the tick after, with its death already on
         * every client's screen, the next hit double-books the death and the
         * client shows a frozen corpse. Caught for every npc in the world
         * rather than in one encounter's test, because the next encounter to
         * make this mistake will not be the Maiden.
         *
         * A removal the script already asked for is the third way to end it:
         * `ToriRSServer_WorldNpcFree` holds it (`free_wanted`) only so the
         * death animation plays in full, and it goes through without anything
         * more from content. The Wardens' energy orbs do exactly this: the
         * death on the end tile, `npc_del` on the next pass.
         */
        /* Stamp the tick the death seq was played on. `ToriRSServer_AnimPlayNpc`
         * has no server pointer to read the clock from, and cleanup runs at the
         * end of the very tick it was played, so this is that tick. */
        if( srv->npcs[i].death_seq_sent && srv->npcs[i].death_seq_tick < 0 )
            srv->npcs[i].death_seq_tick = srv->tick;
        /* The held removal, now that this tick's NPC_INFO has gone out. */
        if( (srv->npcs[i].free_deferred_for_anim ||
             srv->npcs[i].free_wanted) && srv->npcs[i].active )
            ToriRSServer_WorldNpcFree(srv, i);
        if( srv->npcs[i].scripted_death_pending > 0 && srv->npcs[i].active )
        {
            if( --srv->npcs[i].scripted_death_pending == 0 &&
                srv->npcs[i].hitpoints > 0 && srv->npcs[i].death_tick < 0 &&
                !srv->npcs[i].free_wanted )
            {
                srv->scripted_death_violations++;
                fprintf(stderr,
                        "torirsserver: CONTENT CONTRACT: npc type %d (slot %d) was shown "
                        "its death animation (seq %d) by a script and is still alive "
                        "a tick later (%d hp, not dying) — a hit now double-books the "
                        "death and the client shows a frozen corpse. Zero its "
                        "hitpoints (npc_statsub) or arm a real death.\n",
                        srv->npcs[i].type, i, srv->npcs[i].death_seq,
                        srv->npcs[i].hitpoints);
            }
        }
    }

    /* Shared shop stock, one nudge per baseline slot toward its target count
     * (docs/SHOPS_PLAN.md §3.4) — LostCity's World.ts puts this in the same
     * cleanup phase, right after the npc reset above. Marks dirty rows; the
     * client repaints on its own via `if_setoninvtransmit`, so nothing else
     * has to know a restock happened. */
    ToriRSServer_ShopRestockTick(srv, srv->tick);

    /* Every player's NPC_INFO for this tick is behind us (phase_clients_out
     * already ran) — slots freed this tick can now actually be reused. See
     * docs/torirs_server_npc_slot_reap.md. */
    ToriRSServer_WorldNpcReap(srv);
    /* Same reasoning, same timing, for pids — see ToriRSServer_WorldPlayerFree. */
    ToriRSServer_WorldPlayerReap(srv);
    /* The tick's packets are all out: recordings write them as whole records. */
    ToriRSServer_RecordingTick();

    /* The zones' event buffers, now that every client has been given them. The
     * state they hold — loc records, obj and npc membership — is not touched. */
    ToriRSServer_ZoneReset(srv);
}

static char const* const g_tick_bd_names[TICK_BD_PHASES] = {
    "world",  "clients_in", "npc_events", "npcs",    "players", "logouts",    "logins",
    "zones",  "worldmap",   "vessels",    "info",    "clients_out", "cleanup"
};

static char const* const g_pp_names[PP_COUNT] = {
    "scripts", "face", "locked",          "interact_pre",
    "advance", "interact_post", "tail"
};

static void
world_tick_body(struct ToriRSServer* srv);

/*
 * One server tick, as a checked scope inside this thread's FRAME.
 *
 * Not a FRAME reset: in the embedded build this runs inside the client's
 * frame, on the client's thread, and a reset here would wipe the client's
 * scratch mid-frame. So the tick marks the frame on entry and, on exit,
 * checks that everything it took from ToriMem_Frame() was freed or rewound
 * before rewinding to the mark (src/mem/torirs_mem.h).
 */
void
ToriRSServer_WorldTick(struct ToriRSServer* srv)
{
    struct ToriMem_Group* frame = ToriMem_Frame();
    struct ToriMem_Mark tick = ToriMem_Mark(frame);
    world_tick_body(srv);
    ToriMem_CheckedRewind(frame, tick);
}

static void
world_tick_body(struct ToriRSServer* srv)
{
    struct ToriRSServerPlayer* player;
    uint64_t bd[TICK_BD_PHASES];
    uint64_t bd_t;
    uint64_t bd_t0;
    int bd_on = tick_bd_on();
    int bd_i = 0;

#define BD_MARK()                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( bd_on )                                                                                \
        {                                                                                          \
            uint64_t bd_now = tick_bd_now_us();                                                    \
            bd[bd_i++] = bd_now - bd_t;                                                            \
            bd_t = bd_now;                                                                         \
        }                                                                                          \
    } while( 0 )

    memset(bd, 0, sizeof(bd));
    memset(g_pp, 0, sizeof(g_pp));
    g_ToriRSServer_ScriptUs = 0;
    g_ToriRSServer_ScriptRuns = 0;
    g_ToriRSServer_ScriptSlowUs = 0;
    g_ToriRSServer_ScriptSlowName[0] = '\0';
    g_collision_route_us = 0;
    g_collision_route_calls = 0;
    g_collision_route_tiles = 0;
    g_ssvm_ops = 0;
    /* 150 KB of counters, cleared only for a run that is going to read them. The
     * VM fills them under its own switch; this one keeps the clear off a tick
     * that has no breakdown to print. */
    if( bd_on )
    {
        memset(g_ssvm_op_us, 0, sizeof(g_ssvm_op_us));
        memset(g_ssvm_op_hits, 0, sizeof(g_ssvm_op_hits));
    }
    bd_t = bd_on ? tick_bd_now_us() : 0;
    bd_t0 = bd_t;

    /*
     * The tick borrows `active_player` and gives it back.
     *
     * Every per-player phase below moves it, so without this a caller that had
     * set it — a host between ticks, the selftest driving one player directly —
     * would find it pointing at whoever the pool happened to end on. Restoring
     * is not the same as it being meaningless outside a phase: it is, and a
     * host that reads it without having set it is reading a leftover.
     */
    struct ToriRSServerPlayer* caller_active = srv->active_player;

    srv->tick++;
    /* Squares nobody has held for their linger leave the collision store. */
    ToriRSServer_SceneSquaresSweep(srv->tick);
    /*
     * The tick boundary the hot-reload contract swaps at (docs/serverpack.md):
     * nothing is mid-instruction, the last tick's output is out, and this
     * tick's phases have not looked at a table yet. The control link reads its
     * requests and applies a RELOAD here, so CACHE_INVALIDATE and the REBUILD
     * it owes go out in THIS tick's clients_out, invalidation first; and the
     * script tables nothing runs on any more are freed. One branch with no
     * control connection and nothing retired.
     */
    ToriRSServer_ControlTick(srv);

    phase_world(srv);
    BD_MARK();
    phase_clients_in(srv);
    BD_MARK();
    phase_npc_events(srv);
    BD_MARK();
    phase_npcs(srv);
    BD_MARK();
    phase_players(srv);
    /* Friends chat: the answers to last tick's joins and any settings window
     * that has run its 100 ticks (torirs_server_friendchat.h). */
    ToriRSServer_FriendchatTick(srv);
    /* The tick log's tiles: after every npc and every player has moved, so a
     * PLAYER_TILE row is the tile the NEXT tick's npcs will scan
     * (ENCOUNTER_TIMING.md section 1). One branch while the log is off. */
    ToriRSServer_TicklogTickEnd(srv);
    BD_MARK();
    phase_logouts(srv);
    BD_MARK();
    phase_logins(srv);
    BD_MARK();
    phase_zones(srv);
    BD_MARK();
    /* After movement, before the info streams: the world map marker is derived
     * state, and this is the only place it can be refreshed with the tile the
     * player will actually be reported on. */
    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        if( player->login_scene_pending || player->rebuild_scene_pending )
            continue;
        ToriRSServer_WorldSetActive(srv, player);
        ToriRSServer_WorldMapTick(srv);
    }
    BD_MARK();
    /* Vessels move after every actor has, and before the info streams, so the
     * tick a hull advances is the tick S2's WORLDENTITY_INFO will describe it
     * on — never a frame behind the players standing on it
     * (docs/SAILING_PLAN.md S1). */
    ToriRSServer_VesselTickAll(srv);
    /*
     * A hull the water refused parks silently, and the helmsman has just been
     * told the opposite ("the boat gets under way"). Report it to whoever is
     * steering, once per park — the same shape as every other "you cannot do
     * that" line, and content's to word (ToriRSServer_Say: silent when the
     * pack defines no `[proc,sailing_boat_blocked]`, never a C sentence).
     */
    TORIRSSERVER_FOR_EACH_PLAYER(srv, player)
    {
        struct ToriRSServerVessel* helmed = player_helm_vessel(srv, player);

        if( !helmed ) helmed=player_crew_helm_vessel(srv,player);

        if( !helmed || !ToriRSServer_VesselTakeBlocked(helmed) )
            continue;
        ToriRSServer_WorldSetActive(srv, player);
        ToriRSServer_Say(srv, "sailing_boat_blocked", NULL);
    }
    BD_MARK();
    phase_info(srv);
    BD_MARK();
    phase_clients_out(srv);
    BD_MARK();
    phase_cleanup(srv);
    BD_MARK();

    /* The account database's view of everyone's stats: each player once per
     * TORIRSSERVER_HISCORESLOG_FLUSH_TICKS, staggered by slot so a full world's
     * comparisons do not all land on one tick. */
    if( srv->hiscores_log )
    {
        struct ToriRSServerPlayer* logged;

        TORIRSSERVER_FOR_EACH_PLAYER(srv, logged)
        {
            int slot = (int)(logged - srv->players);

            if( logged->login_scene_pending ||
                (srv->tick + slot) % TORIRSSERVER_HISCORESLOG_FLUSH_TICKS != 0 )
                continue;
            ToriRSServer_HiscoresLogStats(srv->hiscores_log, logged, (long long)time(NULL));
        }
    }

    ToriRSServer_WorldSetActive(srv, caller_active);

    if( bd_on )
    {
        uint64_t total = tick_bd_now_us() - bd_t0;

        if( total >= (uint64_t)g_tick_bd_ms * 1000u )
        {
            FILE* out = g_tick_bd_out;

            fprintf(out, "server_bd: tick %d total %.2f ms |", srv->tick, total / 1000.0);
            for( int i = 0; i < TICK_BD_PHASES; i++ )
                if( bd[i] >= 100 )
                    fprintf(out, " %s %.2f", g_tick_bd_names[i], bd[i] / 1000.0);
            fprintf(out, " || players:");
            for( int i = 0; i < PP_COUNT; i++ )
                if( g_pp[i] >= 100 )
                    fprintf(out, " %s %.2f", g_pp_names[i], g_pp[i] / 1000.0);
            fprintf(out, " || script %.2f x%d ops %llu route %.2f x%d tiles %d",
                    g_ToriRSServer_ScriptUs / 1000.0, g_ToriRSServer_ScriptRuns,
                    (unsigned long long)g_ssvm_ops, g_collision_route_us / 1000.0,
                    g_collision_route_calls, g_collision_route_tiles);
            if( g_ToriRSServer_ScriptSlowName[0] )
                fprintf(out, " slowest %s %.2f", g_ToriRSServer_ScriptSlowName,
                        g_ToriRSServer_ScriptSlowUs / 1000.0);

            /* The tick's four costliest engine ops, by name. Empty unless
             * TORIRS_SSVM_OPS=1 armed the VM's per-instruction clock. Selection
             * is a scan per rank with the ones already printed struck out; four
             * passes over the opcode space is nothing against a tick already
             * slow enough to be printed. */
            {
                int taken[4];
                int n_taken = 0;

                for( int rank = 0; rank < 4; rank++ )
                {
                    int best = -1;

                    for( int i = 0; i < SSVM_OP_TIMING_MAX; i++ )
                    {
                        int skip = 0;

                        if( g_ssvm_op_us[i] == 0 )
                            continue;
                        for( int t = 0; t < n_taken; t++ )
                            skip |= taken[t] == i;
                        if( skip )
                            continue;
                        if( best < 0 || g_ssvm_op_us[i] > g_ssvm_op_us[best] )
                            best = i;
                    }
                    if( best < 0 )
                        break;
                    taken[n_taken++] = best;
                    fprintf(out, " | op %s %.2f x%d", SSVM_OpcodeName(best),
                            g_ssvm_op_us[best] / 1000.0, g_ssvm_op_hits[best]);
                }
            }
            fprintf(out, "\n");
        }
    }

#undef BD_MARK
}

void
ToriRSServer_WorldSoundArea(
    struct ToriRSServer* srv,
    int sound,
    int delay,
    int x,
    int z,
    int level,
    int range,
    int drop_off)
{
    ToriRSServer_WorldSoundAreaLoops(srv, sound, 1, delay, x, z, level, range, drop_off);
}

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
    int drop_off)
{
    int const zone_packet =
        ToriRSServer_ZoneSubSupported(srv->wire, TORIRSSERVER_ZONE_EV_SOUNDAREA);
    int const coord = ToriRSServer_CoordPack(level, x, z);

    assert(srv);
    if( zone_packet )
        ToriRSServer_ZoneSoundArea(srv, x, z, level, sound, loops, delay, range, drop_off);
    for( int i = 0; i < srv->player_count; i++ )
    {
        struct ToriRSServerPlayer* p = &srv->players[i];
        int dx;
        int dz;

        if( !p->active || p->level != level )
            continue;
        dx = p->x - x;
        dz = p->z - z;
        if( dx < 0 )
            dx = -dx;
        if( dz < 0 )
            dz = -dz;
        if( (dx > dz ? dx : dz) > range )
            continue;
        /* The stand-in is a real synth; -1 has nothing to play. */
        if( !zone_packet && sound >= 0 )
            ToriRSServer_SendSynthSound(p, sound, loops, delay);
        ToriRSServer_TicklogSoundArea(srv, p, sound, loops, delay, coord, range, drop_off);
    }
}

/* ------------------------------------------------------------------ */
/* Live reload: squares and spawns (torirs_server_control.h)           */
/* ------------------------------------------------------------------ */

/* Players owed a REBUILD_REGION that says reload=1, by pool slot. File-static
 * for the reason the static roster is (one world per process at a time, and
 * torirs_server.h closed to this change). */
static uint8_t g_rebuild_reload[TORIRSSERVER_PLAYER_MAX];

int
ToriRSServer_WorldTakeRebuildReload(struct ToriRSServerPlayer* player)
{
    int slot;
    int owed;

    assert(player);
    assert(player->world);
    slot = (int)(player - player->world->players);
    assert(slot >= 0);
    assert(slot < TORIRSSERVER_PLAYER_MAX);
    owed = g_rebuild_reload[slot];
    g_rebuild_reload[slot] = 0;
    return owed;
}

static int
window_covers_any(
    const struct ToriRSServerSceneWindow* window,
    const int* map_x,
    const int* map_z,
    int count)
{
    for( int i = 0; i < count; i++ )
        if( ToriRSServer_SceneWindowCoversSquare(window, map_x[i], map_z[i]) )
            return 1;
    return 0;
}

/*
 * The map-square half of a live reload (docs/MAPED_DESIGN.html #run). The
 * store re-reads the squares (ToriRSServer_SceneReloadSquares); every window
 * that covers one is built again, because a window's collision view is a copy
 * of the squares it held when it was built; and every player whose window
 * covers one is owed exactly one REBUILD, through the ordinary barrier
 * (phase_clients_out sends it and waits for MAP_BUILD_COMPLETE), so the client
 * drops the scene it holds and loads the squares again. Their zones are reset
 * for the same reason maybe_rebuild resets them: the client's new scene holds
 * no zone state, and phase 10 re-states each one.
 */
int
ToriRSServer_WorldReloadSquares(
    struct ToriRSServer* srv,
    const int* map_x,
    const int* map_z,
    int count)
{
    assert(srv);
    if( count <= 0 )
        return 0;
    assert(map_x);
    assert(map_z);
    /* The one time the server opens its cache again: the editor's build has
     * just rewritten it, and the handle opened at boot holds the reference
     * tables (and, for a replaced file, the inode) from before. */
    ToriRSServer_CacheReopen(srv);
    return ToriRSServer_WorldReloadSquaresHeld(srv, map_x, map_z, count);
}

int
ToriRSServer_WorldReloadSquaresHeld(
    struct ToriRSServer* srv,
    const int* map_x,
    const int* map_z,
    int count)
{
    int reloaded;
    int resident = 0;
    int owed = 0;

    assert(srv);
    if( count <= 0 )
        return 0;
    assert(map_x);
    assert(map_z);
    if( !srv->cache )
        return 0;
    reloaded = ToriRSServer_SceneReloadSquares(srv->cache, map_x, map_z, count, &resident);
    if( window_covers_any(ToriRSServer_SceneWindowRoot(), map_x, map_z, count) )
        ToriRSServer_WorldSceneRebuild(srv);
    for( int i = 0; i < srv->player_count; i++ )
    {
        struct ToriRSServerPlayer* player = &srv->players[i];

        if( !player->active )
            continue;
        if( !window_covers_any(ToriRSServer_PlayerSceneWindow(player), map_x, map_z, count) )
            continue;
        world_player_scene_build(srv, player);
        player->rebuild_pending = 1;
        player->place_dirty = 1;
        ToriRSServer_ZonePlayerReset(player);
        player->move_count = 0;
        g_rebuild_reload[i] = 1;
        owed++;
    }
    /* A build may have moved the active player's binding. */
    ToriRSServer_WorldSetActive(srv, srv->active_player);
    fprintf(stderr, "torirsserver: reload: %d square(s) current (%d were held), %d player(s) "
                    "owed a REBUILD\n",
            reloaded, resident, owed);
    return reloaded;
}

int
ToriRSServer_WorldReloadOweRebuild(struct ToriRSServer* srv)
{
    int owed = 0;

    assert(srv);
    for( int i = 0; i < srv->player_count; i++ )
    {
        struct ToriRSServerPlayer* player = &srv->players[i];

        if( !player->active )
            continue;
        world_player_scene_build(srv, player);
        player->rebuild_pending = 1;
        player->place_dirty = 1;
        ToriRSServer_ZonePlayerReset(player);
        player->move_count = 0;
        g_rebuild_reload[i] = 1;
        owed++;
    }
    ToriRSServer_WorldSetActive(srv, srv->active_player);
    return owed;
}

struct SpawnKey
{
    int id;
    int x;
    int z;
    int level;
    int index;
};

static int
spawn_key_compare(
    const void* a,
    const void* b)
{
    const struct SpawnKey* left = a;
    const struct SpawnKey* right = b;

    if( left->id != right->id )
        return left->id < right->id ? -1 : 1;
    if( left->x != right->x )
        return left->x < right->x ? -1 : 1;
    if( left->z != right->z )
        return left->z < right->z ? -1 : 1;
    if( left->level != right->level )
        return left->level < right->level ? -1 : 1;
    return left->index < right->index ? -1 : (left->index > right->index);
}

/*
 * Pair two spawn lists by (id, x, z, level), equal keys in index order:
 * `old_to_new[i]` is the new index of old spawn i, or -1 when it went;
 * `new_matched[j]` is 1 when new spawn j existed before. Sorted merge, not a
 * scan of one list per entry of the other: the roster is ~23k rows.
 */
static void
spawn_pair(
    struct SpawnKey* old_keys,
    int old_count,
    struct SpawnKey* new_keys,
    int new_count,
    int* old_to_new,
    uint8_t* new_matched)
{
    int i = 0;
    int j = 0;

    if( old_count > 0 )
        qsort(old_keys, (size_t)old_count, sizeof(*old_keys), spawn_key_compare);
    if( new_count > 0 )
        qsort(new_keys, (size_t)new_count, sizeof(*new_keys), spawn_key_compare);
    for( int k = 0; k < old_count; k++ )
        old_to_new[k] = -1;
    for( int k = 0; k < new_count; k++ )
        new_matched[k] = 0;
    while( i < old_count && j < new_count )
    {
        struct SpawnKey a = old_keys[i];
        struct SpawnKey b = new_keys[j];
        int order;

        a.index = b.index = 0;
        order = spawn_key_compare(&a, &b);
        if( order < 0 )
            i++;
        else if( order > 0 )
            j++;
        else
        {
            old_to_new[old_keys[i].index] = new_keys[j].index;
            new_matched[new_keys[j].index] = 1;
            i++;
            j++;
        }
    }
}

/* A map spawn of `obj_id` on that tile, standing or waiting to come back. */
static void
ground_spawn_remove(
    struct ToriRSServer* srv,
    const struct ToriRSServerMapObjSpawn* spawn)
{
    for( int slot = 0; slot < TORIRSSERVER_GROUND_MAX; slot++ )
    {
        struct ToriRSServerGroundObj* obj = &srv->ground[slot];

        if( !obj->is_spawn || obj->obj_id != spawn->obj_id || obj->x != spawn->x ||
            obj->z != spawn->z || obj->level != spawn->level )
            continue;
        if( !obj->active && obj->respawn_tick < 0 )
            continue;
        obj->respawn_tick = -1;
        ground_clear(srv, slot);
        obj->is_spawn = 0;
        return;
    }
}

/*
 * The spawn half of a live reload. The contract lists spawns as boot-only;
 * the editor needs them most, so: the edited lane's changed files are read
 * again (ToriRSServer_ContentReloadSpawnFiles, which refuses the generated
 * lane), the new roster is paired with the old by (id, tile, level), an npc
 * standing for a spawn that went is taken out the way the roster sync retires
 * one (the ordinary NPC_INFO remove, no death), the survivors are re-indexed,
 * and a spawn that is new stands up through world_static_npcs_sync like any
 * other roster entry a window reaches. Ground spawns are cleared or added.
 */
/* The spawn tables before a reload rebuilds them in place: the npc keys and
 * a copy of the ground rows. */
struct SpawnReloadOld
{
    struct SpawnKey* keys;
    int npc_count;
    struct ToriRSServerMapObjSpawn* objs;
    int obj_count;
};

static void
spawn_reload_capture(struct SpawnReloadOld* old)
{
    const struct ToriRSServerMapNpcSpawn* npcs;
    const struct ToriRSServerMapObjSpawn* objs;

    memset(old, 0, sizeof(*old));
    npcs = ToriRSServer_ContentNpcSpawns(&old->npc_count);
    objs = ToriRSServer_ContentObjSpawns(&old->obj_count);
    if( old->npc_count > 0 )
    {
        old->keys =
            ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)old->npc_count * sizeof(*old->keys));
        assert(old->keys);
        for( int i = 0; i < old->npc_count; i++ )
        {
            old->keys[i].id = npcs[i].npc_id;
            old->keys[i].x = npcs[i].x;
            old->keys[i].z = npcs[i].z;
            old->keys[i].level = npcs[i].level;
            old->keys[i].index = i;
        }
    }
    if( old->obj_count > 0 )
    {
        old->objs =
            ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)old->obj_count * sizeof(*old->objs));
        assert(old->objs);
        memcpy(old->objs, objs, (size_t)old->obj_count * sizeof(*old->objs));
    }
}

static void
spawn_reload_old_free(struct SpawnReloadOld* old)
{
    ToriMem_Free(ToriMem_ServerWorld(), old->keys);
    ToriMem_Free(ToriMem_ServerWorld(), old->objs);
    memset(old, 0, sizeof(*old));
}

static int spawn_reload_apply(struct ToriRSServer* srv, struct SpawnReloadOld* old);

int
ToriRSServer_WorldReloadSpawns(
    struct ToriRSServer* srv,
    const char* scripts_dir,
    const char* const* files,
    int file_count,
    struct ToriRSServerReloadResult* result)
{
    struct SpawnReloadOld old;

    assert(srv);
    if( file_count <= 0 )
        return 0;
    /* The old tables, copied: the reload rebuilds the arrays in place. */
    spawn_reload_capture(&old);
    if( !ToriRSServer_ContentReloadSpawnFiles(scripts_dir, files, file_count, result) )
    {
        spawn_reload_old_free(&old);
        return 0;
    }
    return spawn_reload_apply(srv, &old);
}

int
ToriRSServer_WorldReloadSpawnsStaged(
    struct ToriRSServer* srv,
    struct ToriRSServerSpawnsStaged* staged)
{
    struct SpawnReloadOld old;

    assert(srv);
    assert(staged);
    spawn_reload_capture(&old);
    ToriRSServer_ContentSpawnsInstall(staged);
    return spawn_reload_apply(srv, &old);
}

/* The new tables against `old` (freed here): npcs paired, retired, stood up;
 * ground objs cleared or added. The count of rows that went or came. */
static int
spawn_reload_apply(
    struct ToriRSServer* srv,
    struct SpawnReloadOld* old)
{
    int old_npc_count = old->npc_count;
    int old_obj_count = old->obj_count;
    struct ToriRSServerMapObjSpawn* old_objs = old->objs;
    struct SpawnKey* old_keys = old->keys;
    struct SpawnKey* new_keys = NULL;
    int* old_to_new = NULL;
    uint8_t* new_matched = NULL;
    uint8_t* realised = NULL;
    const struct ToriRSServerMapNpcSpawn* new_npcs;
    const struct ToriRSServerMapObjSpawn* new_objs;
    int new_npc_count = 0;
    int new_obj_count = 0;
    int changed = 0;
    int removed_npcs = 0;
    int added_npcs = 0;

    new_npcs = ToriRSServer_ContentNpcSpawns(&new_npc_count);
    new_objs = ToriRSServer_ContentObjSpawns(&new_obj_count);

    /* npcs */
    if( new_npc_count > 0 )
    {
        new_keys = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)new_npc_count * sizeof(*new_keys));
        assert(new_keys);
        new_matched = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)new_npc_count);
        assert(new_matched);
        for( int j = 0; j < new_npc_count; j++ )
        {
            new_keys[j].id = new_npcs[j].npc_id;
            new_keys[j].x = new_npcs[j].x;
            new_keys[j].z = new_npcs[j].z;
            new_keys[j].level = new_npcs[j].level;
            new_keys[j].index = j;
        }
    }
    if( old_npc_count > 0 )
    {
        old_to_new = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)old_npc_count * sizeof(int));
        assert(old_to_new);
    }
    spawn_pair(old_keys, old_npc_count, new_keys, new_npc_count, old_to_new, new_matched);

    if( new_npc_count > 0 )
    {
        realised = ToriMem_Calloc(ToriMem_ServerWorld(), (size_t)new_npc_count, 1);
        assert(realised);
    }
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        int index = npc->static_spawn;

        if( index < 0 || index >= old_npc_count )
            continue;
        if( old_to_new[index] >= 0 )
        {
            npc->static_spawn = old_to_new[index];
            if( npc->active )
                realised[old_to_new[index]] = 1;
            continue;
        }
        npc->static_spawn = -1;
        if( !npc->active )
            continue;
        npc_set_occupancy(npc, 0);
        ToriRSServer_WorldNpcFree(srv, slot);
        ToriRSServer_ZoneNpcRefile(srv, slot);
    }
    for( int i = 0; i < old_npc_count; i++ )
        removed_npcs += old_to_new[i] < 0;
    for( int j = 0; j < new_npc_count; j++ )
        added_npcs += !new_matched[j];
    ToriMem_Free(ToriMem_ServerWorld(), g_static_realised);
    g_static_realised = realised;
    g_static_realised_count = realised ? new_npc_count : 0;
    world_static_npcs_sync(srv);
    changed += removed_npcs + added_npcs;

    /* ground objs: the same pairing, then clear what went and add what came */
    {
        struct SpawnKey* ok = NULL;
        struct SpawnKey* nk = NULL;
        int* o2n = NULL;
        uint8_t* nm = NULL;
        int removed_objs = 0;
        int added_objs = 0;

        if( old_obj_count > 0 )
        {
            ok = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)old_obj_count * sizeof(*ok));
            o2n = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)old_obj_count * sizeof(int));
            assert(ok);
            assert(o2n);
            for( int i = 0; i < old_obj_count; i++ )
            {
                ok[i].id = old_objs[i].obj_id;
                ok[i].x = old_objs[i].x;
                ok[i].z = old_objs[i].z;
                ok[i].level = old_objs[i].level;
                ok[i].index = i;
            }
        }
        if( new_obj_count > 0 )
        {
            nk = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)new_obj_count * sizeof(*nk));
            nm = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)new_obj_count);
            assert(nk);
            assert(nm);
            for( int j = 0; j < new_obj_count; j++ )
            {
                nk[j].id = new_objs[j].obj_id;
                nk[j].x = new_objs[j].x;
                nk[j].z = new_objs[j].z;
                nk[j].level = new_objs[j].level;
                nk[j].index = j;
            }
        }
        spawn_pair(ok, old_obj_count, nk, new_obj_count, o2n, nm);
        for( int i = 0; i < old_obj_count; i++ )
        {
            if( o2n[i] >= 0 )
                continue;
            ground_spawn_remove(srv, &old_objs[i]);
            removed_objs++;
        }
        for( int j = 0; j < new_obj_count; j++ )
        {
            if( nm[j] )
                continue;
            ToriRSServer_WorldObjAdd(srv, new_objs[j].obj_id, new_objs[j].count, new_objs[j].x,
                                     new_objs[j].z, new_objs[j].level, -1);
            added_objs++;
        }
        changed += removed_objs + added_objs;
        fprintf(stderr, "torirsserver: reload: spawns: npcs -%d +%d, objs -%d +%d\n", removed_npcs,
                added_npcs, removed_objs, added_objs);
        ToriMem_Free(ToriMem_ServerWorld(), ok);
        ToriMem_Free(ToriMem_ServerWorld(), nk);
        ToriMem_Free(ToriMem_ServerWorld(), o2n);
        ToriMem_Free(ToriMem_ServerWorld(), nm);
    }

    ToriMem_Free(ToriMem_ServerWorld(), old_keys);
    ToriMem_Free(ToriMem_ServerWorld(), new_keys);
    ToriMem_Free(ToriMem_ServerWorld(), old_to_new);
    ToriMem_Free(ToriMem_ServerWorld(), new_matched);
    ToriMem_Free(ToriMem_ServerWorld(), old_objs);
    return changed;
}
