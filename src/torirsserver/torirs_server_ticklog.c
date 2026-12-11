/*
 * The tick log: the server's own per-tick record of an encounter.
 *
 * Why it exists. A raid test is defensible only when the numbers it claims --
 * "Maiden attacks every 10 ticks", "the Xarpus spit resolved against the tile
 * the player stood on the tick before" -- are MEASURED on our server, the same
 * way Blert measures them on the live game (docs/RAID_ORCHESTRATOR.md sections
 * 2, 4 and 6). The client cannot measure them: it sees animations a frame late
 * and has no idea which tick the server resolved a hit on. So the server
 * writes down what it did, on the tick it did it, and the quest driver reads
 * the rows back (src/plugin/torirs_plugin_drive_ticklog.c,
 * script/plugins/quest_driver/ticklog.lua).
 *
 * What is recorded is the event set tools/verify_tob_timings.py reads from
 * Blert -- npc attack starts (every npc animation goes through
 * ToriRSServer_AnimPlayNpc, C or content), projectiles, hits both ways,
 * spawns, deaths, type changes, loc and ground changes, and every sound, music
 * track and jingle sent to a player -- and the presentation the recorders read
 * off the player and the room (a player's animation and graphic, a loc's
 * animation, an npc's overhead line) -- plus the tiles: a
 * PLAYER_TILE row for every player every tick (after phase_players, so the
 * row is the tile the player's turn left them on, which is the tile every npc
 * acting on the NEXT tick will scan; ENCOUNTER_TIMING.md section 1) and an
 * NPC_TILE row only when an npc's tile changed, so Bloat's walk and the
 * Nylocas lanes are in the log without a row per idle npc per tick.
 *
 * It is OFF unless enabled, and every hook starts with the same one test, so
 * a quest run that never asks pays one branch per event.
 *
 * One world at a time. The embedded server has exactly one; the selftest
 * enables it on the world it is testing. That is what lets the two hooks that
 * are only handed an npc pointer (the animation funnel and the type change,
 * neither of which takes the world) find their slot and their tick.
 */

#include "torirs_server.h"
#include "mem/torirs_mem.h"
#include "torirs_server_content.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The bits of a varp that are a clock (map_clock, the date fields of varp 3077),
 * which the varp rows leave out. */
static uint32_t
ticklog_varp_clock_bits(int varp)
{
    static int map_clock = -2;
    static int date_vars = -2;

    if( map_clock == -2 )
    {
        map_clock = ToriRSServer_WorldVarp("varp3079_map_clock");
        date_vars = ToriRSServer_WorldVarp("varp3077_date_vars");
    }
    if( varp == map_clock )
        return 0xffffffffu;
    if( varp == date_vars )
        return 0xffffu;
    return 0;
}

/* A VARP row's label: the varp's content name, so a lane comparison reads
 * `varp7532_tob_damage_dealt` rather than 6857. The pack's reverse map is a
 * linear scan, so each id is looked up once. */
static char const*
ticklog_varp_name(int varp)
{
    /* By varp slot (ToriRSServer_VarpSlot). */
    static char const* names[TORIRSSERVER_VARP_SLOTS];
    static unsigned char looked[TORIRSSERVER_VARP_SLOTS];
    int const slot = ToriRSServer_VarpSlot(varp);

    assert(varp >= 0);
    assert(slot >= 0);
    if( !looked[slot] )
    {
        names[slot] = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_VARP, varp);
        looked[slot] = 1;
    }
    return names[slot];
}

struct TicklogState
{
    /* The world being logged, or NULL when the log is off. */
    struct ToriRSServer* srv;
    struct ToriRSServerTicklogRow* rows;
    int count;
    int capacity;
    int start_tick;
    char* path;
    FILE* out;
    /* The last tile each npc slot was reported on, packed, plus one (0 =
     * nothing reported yet), and the slot generation it belonged to: a reused
     * slot is a different npc and its first tile is a change. */
    int32_t npc_tile_plus1[TORIRSSERVER_NPC_MAX];
    uint16_t npc_generation[TORIRSSERVER_NPC_MAX];
    /* The slot generation whose spawn angle has been written, plus one. */
    uint32_t npc_info_gen_plus1[TORIRSSERVER_NPC_MAX];
    int dealer_npc;
    /* The script whose `npc_damage` is being applied, or NULL: the HIT_NPC
     * row's label, so a room's own damage (a battery's blast, a sword) is
     * told from a raider's attack, whose script runs as that raider too. */
    char const* hit_source;
    /* Each player's `last_input_tick` as the previous RAIDER row saw it. The
     * stamp alone cannot say "this tick": an in-process client's packets are
     * handled BETWEEN ticks, stamped with the tick that just ended, after that
     * tick's row was written -- so a RAIDER row's `input 1` means "an input
     * arrived since the last row", which is the next tick's input. */
    int32_t input_seen[TORIRSSERVER_PLAYER_MAX];
};

static struct TicklogState g_ticklog = { .dealer_npc = -1, .start_tick = -1 };

static char const* const k_kind_names[TORIRSSERVER_TICKLOG_KIND_COUNT] = {
    [TORIRSSERVER_TICKLOG_START] = "start",
    [TORIRSSERVER_TICKLOG_MARK] = "mark",
    [TORIRSSERVER_TICKLOG_NPC_ANIM] = "npc_anim",
    [TORIRSSERVER_TICKLOG_NPC_SPOTANIM] = "npc_spotanim",
    [TORIRSSERVER_TICKLOG_PROJECTILE] = "projectile",
    [TORIRSSERVER_TICKLOG_MAP_SPOTANIM] = "map_spotanim",
    [TORIRSSERVER_TICKLOG_HIT_PLAYER] = "hit_player",
    [TORIRSSERVER_TICKLOG_DIGEST] = "digest",
    [TORIRSSERVER_TICKLOG_VARP] = "varp",
    [TORIRSSERVER_TICKLOG_NPC_STATE] = "npc_state",
    [TORIRSSERVER_TICKLOG_PLAYER_STATE] = "player_state",
    [TORIRSSERVER_TICKLOG_HIT_NPC] = "hit_npc",
    [TORIRSSERVER_TICKLOG_NPC_SPAWN] = "npc_spawn",
    [TORIRSSERVER_TICKLOG_NPC_DEATH] = "npc_death",
    [TORIRSSERVER_TICKLOG_NPC_FREE] = "npc_free",
    [TORIRSSERVER_TICKLOG_NPC_RETYPE] = "npc_retype",
    [TORIRSSERVER_TICKLOG_LOC_SET] = "loc_set",
    [TORIRSSERVER_TICKLOG_OBJ_ADD] = "obj_add",
    [TORIRSSERVER_TICKLOG_PLAYER_TILE] = "player_tile",
    [TORIRSSERVER_TICKLOG_NPC_TILE] = "npc_tile",
    [TORIRSSERVER_TICKLOG_NPC_FACE] = "npc_face",
    [TORIRSSERVER_TICKLOG_NPC_INFO] = "npc_info",
    [TORIRSSERVER_TICKLOG_HEAL_PLAYER] = "heal_player",
    [TORIRSSERVER_TICKLOG_PLAYER_HEADBAR_CLEAR] = "player_headbar_clear",
    [TORIRSSERVER_TICKLOG_SOUND] = "sound",
    [TORIRSSERVER_TICKLOG_MUSIC] = "music",
    [TORIRSSERVER_TICKLOG_JINGLE] = "jingle",
    [TORIRSSERVER_TICKLOG_PLAYER_ANIM] = "player_anim",
    [TORIRSSERVER_TICKLOG_PLAYER_SPOTANIM] = "player_spotanim",
    [TORIRSSERVER_TICKLOG_LOC_ANIM] = "loc_anim",
    [TORIRSSERVER_TICKLOG_NPC_SAY] = "npc_say",
    [TORIRSSERVER_TICKLOG_NPC_HEAL] = "npc_heal",
    [TORIRSSERVER_TICKLOG_RAIDER] = "raider",
    [TORIRSSERVER_TICKLOG_INPUT] = "input",
    [TORIRSSERVER_TICKLOG_CONSUME] = "consume",
    [TORIRSSERVER_TICKLOG_HUDBAR] = "hudbar",
    [TORIRSSERVER_TICKLOG_NPC_HEADICON] = "npc_headicon",
    [TORIRSSERVER_TICKLOG_NPC_BODY] = "npc_body",
    [TORIRSSERVER_TICKLOG_NPC_HEADBAR] = "npc_headbar",
    [TORIRSSERVER_TICKLOG_MAP_SPOTANIM_SPECIFIC] = "map_spotanim_specific",
    [TORIRSSERVER_TICKLOG_PLAYER_TINT] = "player_tint",
    [TORIRSSERVER_TICKLOG_NPC_TINT] = "npc_tint",
};

/* A SOUND row's label: where the send came from (the npc source adds the
 * emitting npc's slot and type to it, "npc <slot> <type>"). */
static char const* const k_sound_source_names[TORIRSSERVER_TICKLOG_SOUND_SOURCE_COUNT] = {
    [TORIRSSERVER_TICKLOG_SOUND_SYNTH] = "synth",
    [TORIRSSERVER_TICKLOG_SOUND_AREA] = "area",
    [TORIRSSERVER_TICKLOG_SOUND_DISTANCE] = "distance",
    [TORIRSSERVER_TICKLOG_SOUND_NPC] = "npc",
};

/* A MUSIC row's label. */
static char const* const k_music_source_names[TORIRSSERVER_TICKLOG_MUSIC_SOURCE_COUNT] = {
    [TORIRSSERVER_TICKLOG_MUSIC_SCRIPT] = "script",
    [TORIRSSERVER_TICKLOG_MUSIC_REGION] = "region",
    [TORIRSSERVER_TICKLOG_MUSIC_LOGIN] = "login",
    [TORIRSSERVER_TICKLOG_MUSIC_CLOCK] = "clock",
};

char const*
ToriRSServer_TicklogKindName(int kind)
{
    assert(kind >= 0);
    assert(kind < TORIRSSERVER_TICKLOG_KIND_COUNT);
    return k_kind_names[kind];
}

int
ToriRSServer_TicklogKindFromName(char const* name)
{
    assert(name);
    for( int i = 0; i < TORIRSSERVER_TICKLOG_KIND_COUNT; i++ )
    {
        if( strcmp(k_kind_names[i], name) == 0 )
            return i;
    }
    return -1;
}

static int
ticklog_on_for(const struct ToriRSServer* srv)
{
    return g_ticklog.srv != NULL && g_ticklog.srv == srv;
}

/* The slot of an npc pointer inside the logged world's pool, or -1 when the
 * log is off or the npc belongs to another world. */
static int
ticklog_npc_slot(const struct ToriRSServerNpc* npc)
{
    if( !g_ticklog.srv )
        return -1;
    assert(npc);
    if( npc < &g_ticklog.srv->npcs[0] || npc >= &g_ticklog.srv->npcs[TORIRSSERVER_NPC_MAX] )
        return -1;
    return (int)(npc - &g_ticklog.srv->npcs[0]);
}

static void
ticklog_write_row(const struct ToriRSServerTicklogRow* row)
{
    if( !g_ticklog.out )
        return;
    /* `g` LAST, after the label: tools/verify_tob_timings.py read_ticklog
     * indexes the label as column 9, and a column inserted before it would
     * have turned every label into a number there. */
    fprintf(g_ticklog.out, "%u\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%s\t%d\n",
            (unsigned)row->serial, row->tick, k_kind_names[row->kind], row->a, row->b, row->c,
            row->d, row->e, row->f, row->label, row->g);
}

/* Every row goes through here; `g` is the seventh field, which only
 * HIT_PLAYER and PLAYER_TINT fill (ticklog_push below passes 0 for every
 * other kind). */
static uint32_t
ticklog_push_row(
    int kind,
    int a,
    int b,
    int c,
    int d,
    int e,
    int f,
    int g,
    char const* label)
{
    struct ToriRSServerTicklogRow* row;

    assert(g_ticklog.srv);
    if( g_ticklog.count == g_ticklog.capacity )
    {
        int capacity = g_ticklog.capacity ? g_ticklog.capacity * 2 : 4096;
        struct ToriRSServerTicklogRow* grown = ToriMem_Realloc(
            ToriMem_ServerWorld(), g_ticklog.rows, (size_t)capacity * sizeof(*grown));

        assert(grown);
        g_ticklog.rows = grown;
        g_ticklog.capacity = capacity;
    }
    row = &g_ticklog.rows[g_ticklog.count++];
    memset(row, 0, sizeof(*row));
    row->serial = (uint32_t)g_ticklog.count;
    row->tick = g_ticklog.srv->tick;
    row->kind = kind;
    row->a = a;
    row->b = b;
    row->c = c;
    row->d = d;
    row->e = e;
    row->f = f;
    row->g = g;
    if( label )
    {
        /* Tabs and newlines would split the TSV row; a label is a test's
         * short note, so they become spaces rather than an error. */
        size_t n = strlen(label);

        if( n >= sizeof(row->label) )
            n = sizeof(row->label) - 1;
        for( size_t i = 0; i < n; i++ )
            row->label[i] = (label[i] == '\t' || label[i] == '\n' || label[i] == '\r')
                                ? ' '
                                : label[i];
        row->label[n] = '\0';
    }
    ticklog_write_row(row);
    return row->serial;
}

/*
 * A FILE-ONLY row (raider, input, consume): written to ticklog.tsv, never into
 * the row array. Ledgers print serials ("mark 'room start' at tick 60 (serial
 * 99)"), so a row in the array would have moved every later serial and every
 * kept room's ledger with it. Its serial column repeats the last real row's,
 * which keeps the file in order. t.ticklog.rows() does not see these.
 */
/* The bot runner's reader of the file-only rows (ToriRSServer_TicklogSideSink):
 * an agent needs the raider row's hitpoints and prayer as much as a ledger
 * reader does, and the row array must not hold them. */
static ToriRSServerTicklogSideFn g_side_fn;
static void* g_side_ctx;

void
ToriRSServer_TicklogSideSink(
    ToriRSServerTicklogSideFn fn,
    void* ctx)
{
    g_side_fn = fn;
    g_side_ctx = ctx;
}

static void
ticklog_write_side(
    int kind,
    int a,
    int b,
    int c,
    int d,
    int e,
    int f,
    int g,
    char const* label)
{
    struct ToriRSServerTicklogRow row;

    assert(g_ticklog.srv);
    assert(label);
    if( !g_ticklog.out && !g_side_fn )
        return;
    memset(&row, 0, sizeof(row));
    row.serial = (uint32_t)g_ticklog.count;
    row.tick = g_ticklog.srv->tick;
    row.kind = kind;
    row.a = a;
    row.b = b;
    row.c = c;
    row.d = d;
    row.e = e;
    row.f = f;
    row.g = g;
    snprintf(row.label, sizeof(row.label), "%s", label);
    for( size_t i = 0; row.label[i] != '\0'; i++ )
    {
        if( row.label[i] == '\t' || row.label[i] == '\n' || row.label[i] == '\r' )
            row.label[i] = ' ';
    }
    if( g_side_fn )
        g_side_fn(&row, g_side_ctx);
    if( g_ticklog.out )
        ticklog_write_row(&row);
}

static uint32_t
ticklog_push(
    int kind,
    int a,
    int b,
    int c,
    int d,
    int e,
    int f,
    char const* label)
{
    return ticklog_push_row(kind, a, b, c, d, e, f, 0, label);
}

static void
ticklog_snapshot_npc_tiles(void)
{
    struct ToriRSServer* srv = g_ticklog.srv;

    memset(g_ticklog.npc_tile_plus1, 0, sizeof(g_ticklog.npc_tile_plus1));
    memset(g_ticklog.npc_generation, 0, sizeof(g_ticklog.npc_generation));
    for( int pid = 0; pid < TORIRSSERVER_PLAYER_MAX; pid++ )
        g_ticklog.input_seen[pid] = pid < srv->player_count ? srv->players[pid].last_input_tick : 0;
    for( int slot = 0; slot < srv->npc_slot_max && slot < TORIRSSERVER_NPC_MAX; slot++ )
    {
        const struct ToriRSServerNpc* npc = &srv->npcs[slot];

        if( !npc->active )
            continue;
        g_ticklog.npc_tile_plus1[slot] = ToriRSServer_CoordPack(npc->level, npc->x, npc->z) + 1;
        g_ticklog.npc_generation[slot] = npc->generation;
    }
}

int
ToriRSServer_TicklogEnable(
    struct ToriRSServer* srv,
    char const* path)
{
    assert(srv);
    if( g_ticklog.srv == srv )
        return g_ticklog.start_tick;
    ToriRSServer_TicklogDisable();
    g_ticklog.srv = srv;
    g_ticklog.start_tick = srv->tick;
    g_ticklog.dealer_npc = -1;
    if( path && *path )
    {
        g_ticklog.path = ToriMem_Strdup(ToriMem_ServerWorld(), path);
        assert(g_ticklog.path);
        /* Binary: the log is compared byte for byte across platforms, and a
         * text-mode stream on Windows writes every row's end as CRLF. */
        g_ticklog.out = fopen(path, "wb");
        /* A log the test cannot write to a file is still a log: the rows are
         * kept in memory and read back through the driver. Say so once. */
        if( !g_ticklog.out )
            fprintf(stderr, "torirsserver: ticklog: cannot open %s; rows kept in memory only\n",
                    path);
        else
            fprintf(g_ticklog.out,
                    "ticklog-v1\tserial\ttick\tkind\ta\tb\tc\td\te\tf\tlabel\tg\n");
    }
    ticklog_snapshot_npc_tiles();
    ticklog_push(TORIRSSERVER_TICKLOG_START, srv->tick, 0, 0, 0, 0, 0, NULL);
    if( g_ticklog.out )
        fflush(g_ticklog.out);
    return g_ticklog.start_tick;
}

static void
ticklog_varp_shadow_free(void);

void
ToriRSServer_TicklogDisable(void)
{
    if( g_ticklog.out )
        fclose(g_ticklog.out);
    /* A log enabled again starts from a fresh seed rather than diffing
     * against whatever the last one saw. */
    ticklog_varp_shadow_free();
    ToriMem_Free(ToriMem_ServerWorld(), g_ticklog.rows);
    ToriMem_Free(ToriMem_ServerWorld(), g_ticklog.path);
    g_ticklog.out = NULL;
    g_ticklog.rows = NULL;
    g_ticklog.path = NULL;
    g_ticklog.count = 0;
    g_ticklog.capacity = 0;
    g_ticklog.srv = NULL;
    g_ticklog.start_tick = -1;
    g_ticklog.dealer_npc = -1;
}

int
ToriRSServer_TicklogEnabled(const struct ToriRSServer* srv)
{
    assert(srv);
    return ticklog_on_for(srv);
}

int
ToriRSServer_TicklogStartTick(void)
{
    return g_ticklog.srv ? g_ticklog.start_tick : -1;
}

char const*
ToriRSServer_TicklogPath(void)
{
    return g_ticklog.srv && g_ticklog.out ? g_ticklog.path : NULL;
}

uint32_t
ToriRSServer_TicklogCount(void)
{
    return (uint32_t)g_ticklog.count;
}

int
ToriRSServer_TicklogRead(
    uint32_t after_serial,
    struct ToriRSServerTicklogRow* out,
    int max)
{
    int copied = 0;

    assert(out);
    assert(max > 0);
    /* Serial n lives at index n - 1: rows are never removed while the log is
     * on, so the read is a slice, not a scan. */
    for( uint32_t i = after_serial; i < (uint32_t)g_ticklog.count && copied < max; i++ )
        out[copied++] = g_ticklog.rows[i];
    return copied;
}

/* The npc slot a row is about, or -1 for a kind that names none. */
static int
ticklog_row_npc_slot(const struct ToriRSServerTicklogRow* row)
{
    switch( row->kind )
    {
    case TORIRSSERVER_TICKLOG_NPC_ANIM:
    case TORIRSSERVER_TICKLOG_NPC_SPOTANIM:
    case TORIRSSERVER_TICKLOG_HIT_NPC:
    case TORIRSSERVER_TICKLOG_NPC_SPAWN:
    case TORIRSSERVER_TICKLOG_NPC_DEATH:
    case TORIRSSERVER_TICKLOG_NPC_FREE:
    case TORIRSSERVER_TICKLOG_NPC_RETYPE:
    case TORIRSSERVER_TICKLOG_NPC_TILE:
    case TORIRSSERVER_TICKLOG_NPC_FACE:
    case TORIRSSERVER_TICKLOG_NPC_SAY:
    case TORIRSSERVER_TICKLOG_NPC_HEAL:
    case TORIRSSERVER_TICKLOG_NPC_TINT:
        return row->a;
    case TORIRSSERVER_TICKLOG_HIT_PLAYER:
        return row->b;
    case TORIRSSERVER_TICKLOG_SOUND:
        /* Only an npc's own noise names an npc; its slot rides in the label
         * because all six fields carry the send itself. */
        if( strncmp(row->label, "npc ", 4) == 0 )
            return atoi(row->label + 4);
        return -1;
    default:
        return -1;
    }
}

int
ToriRSServer_TicklogReadFiltered(
    uint32_t after_serial,
    int kind,
    int slot,
    struct ToriRSServerTicklogRow* out,
    int max,
    uint32_t* out_scanned)
{
    int copied = 0;
    uint32_t i = after_serial;

    assert(out);
    assert(max > 0);
    assert(out_scanned);
    for( ; i < (uint32_t)g_ticklog.count && copied < max; i++ )
    {
        const struct ToriRSServerTicklogRow* row = &g_ticklog.rows[i];

        if( kind >= 0 && row->kind != kind )
            continue;
        if( slot >= 0 && ticklog_row_npc_slot(row) != slot )
            continue;
        out[copied++] = *row;
    }
    /* Serial n is index n - 1, so the loop index is the last serial scanned. */
    *out_scanned = i > after_serial ? i : after_serial;
    return copied;
}

uint32_t
ToriRSServer_TicklogMark(char const* label)
{
    uint32_t serial;

    assert(label);
    if( !g_ticklog.srv )
        return 0;
    serial = ticklog_push(TORIRSSERVER_TICKLOG_MARK, 0, 0, 0, 0, 0, 0, label);
    if( g_ticklog.out )
        fflush(g_ticklog.out);
    return serial;
}

/* ------------------------------------------------------------------ hooks */

void
ToriRSServer_TicklogNpcAnim(
    const struct ToriRSServerNpc* npc,
    int seq_id,
    int delay)
{
    int slot;

    if( !g_ticklog.srv )
        return;
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_NPC_ANIM, slot, npc->type, seq_id, delay, 0, 0, NULL);
}

void
ToriRSServer_TicklogNpcSpotanim(
    const struct ToriRSServerNpc* npc,
    int spotanim,
    int height,
    int delay,
    int spot_slot,
    int loop)
{
    int slot;

    if( !g_ticklog.srv )
        return;
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    /* g: 1 for rev 241's loop byte, so a plain graphic's row is unchanged. */
    ticklog_push_row(TORIRSSERVER_TICKLOG_NPC_SPOTANIM, slot, npc->type, spotanim, height, delay,
                     spot_slot, loop ? 1 : 0, NULL);
}

void
ToriRSServer_TicklogNpcHeadicon(
    const struct ToriRSServerNpc* npc,
    int headicon_slot,
    int group,
    int index)
{
    int slot;

    if( !g_ticklog.srv )
        return;
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_NPC_HEADICON, slot, npc->type, headicon_slot, group, index, 0,
                 NULL);
}

void
ToriRSServer_TicklogNpcBody(
    const struct ToriRSServerNpc* npc,
    int model)
{
    int slot;

    if( !g_ticklog.srv )
        return;
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_NPC_BODY, slot, npc->type, model, 0, 0, 0, NULL);
}

void
ToriRSServer_TicklogProjectile(
    const struct ToriRSServer* srv,
    int src_coord,
    int dst_coord,
    int target,
    int spotanim,
    int start_cycle,
    int end_cycle,
    int source)
{
    char label[TORIRSSERVER_TICKLOG_LABEL_MAX];

    if( !ticklog_on_for(srv) )
        return;
    /* "source npc <type>" for a shot that leaves from an npc (sourceIndex). */
    if( source > 0 )
    {
        assert(source - 1 < TORIRSSERVER_NPC_MAX);
        snprintf(label, sizeof(label), "source npc %d", srv->npcs[source - 1].type);
        ticklog_push(TORIRSSERVER_TICKLOG_PROJECTILE, src_coord, dst_coord, target, spotanim,
                     start_cycle, end_cycle, label);
        return;
    }
    ticklog_push(TORIRSSERVER_TICKLOG_PROJECTILE, src_coord, dst_coord, target, spotanim,
                 start_cycle, end_cycle, NULL);
}

void
ToriRSServer_TicklogMapSpotanim(
    const struct ToriRSServer* srv,
    int coord,
    int spotanim,
    int height,
    int delay)
{
    if( !ticklog_on_for(srv) )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_MAP_SPOTANIM, coord, spotanim, height, delay, 0, 0, NULL);
}

void
ToriRSServer_TicklogMapSpotanimSpecific(
    const struct ToriRSServer* srv,
    int coord,
    int spotanim,
    int height,
    int delay,
    int receiver_pid)
{
    if( !ticklog_on_for(srv) )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_MAP_SPOTANIM_SPECIFIC, coord, spotanim, height, delay,
                 receiver_pid, 0, NULL);
}

void
ToriRSServer_TicklogPlayerTint(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int start_cycle,
    int end_cycle,
    int hue,
    int saturation,
    int lightness,
    int weight)
{
    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    ticklog_push_row(TORIRSSERVER_TICKLOG_PLAYER_TINT, player->pid, start_cycle, end_cycle, hue,
                     saturation, lightness, weight, NULL);
}

void
ToriRSServer_TicklogPlayerHeadbarClear(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int healthbar)
{
    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    ticklog_push_row(TORIRSSERVER_TICKLOG_PLAYER_HEADBAR_CLEAR, player->pid, healthbar, 0, 0, 0, 0,
                     0, NULL);
}

void
ToriRSServer_TicklogNpcTint(
    const struct ToriRSServer* srv,
    const struct ToriRSServerNpc* npc,
    int start_cycle,
    int end_cycle,
    int hue,
    int saturation,
    int lightness,
    int weight)
{
    if( !ticklog_on_for(srv) )
        return;
    assert(npc);
    ticklog_push_row(TORIRSSERVER_TICKLOG_NPC_TINT, ticklog_npc_slot(npc), npc->type,
                     (start_cycle << 16) | (end_cycle & 0xffff), hue, saturation, lightness,
                     weight, NULL);
}

void
ToriRSServer_TicklogHitPlayer(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int damage,
    int hitsplat,
    int dealer_pid,
    int raw)
{
    int npc_slot;
    int npc_type = -1;

    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    npc_slot = g_ticklog.dealer_npc;
    if( npc_slot >= 0 && npc_slot < TORIRSSERVER_NPC_MAX )
        npc_type = srv->npcs[npc_slot].type;
    else
        npc_slot = -1;
    /* A script damaging from an npc runs with the victim active, and the
     * `damage` opcode then names the active player as the dealer -- the
     * victim. That is not a player-versus-player hit, so the row names only
     * the npc. */
    if( npc_slot >= 0 && dealer_pid == player->pid )
        dealer_pid = -1;
    ticklog_push_row(TORIRSSERVER_TICKLOG_HIT_PLAYER, player->pid, npc_slot, damage, hitsplat,
                     dealer_pid, npc_type, raw, NULL);
}

void
ToriRSServer_TicklogHitNpc(
    const struct ToriRSServer* srv,
    int slot,
    int damage,
    int hitsplat,
    int raw,
    int dealer_pid)
{
    if( !ticklog_on_for(srv) )
        return;
    assert(slot >= 0);
    assert(slot < TORIRSSERVER_NPC_MAX);
    /* f = the dealing player's pid (-1 when no player dealt it): the lane
     * comparison needs who hit which red, not just how hard (2026-10-09). */
    ticklog_push(TORIRSSERVER_TICKLOG_HIT_NPC, slot, srv->npcs[slot].type, damage, hitsplat, raw,
                 dealer_pid, g_ticklog.hit_source);
}

void
ToriRSServer_TicklogNpcSpawn(
    const struct ToriRSServer* srv,
    int slot)
{
    const struct ToriRSServerNpc* npc;
    int32_t coord;

    if( !ticklog_on_for(srv) )
        return;
    assert(slot >= 0);
    assert(slot < TORIRSSERVER_NPC_MAX);
    npc = &srv->npcs[slot];
    coord = ToriRSServer_CoordPack(npc->level, npc->x, npc->z);
    /* The spawn row carries the tile, so the first NPC_TILE row is the first
     * step, not the spawn. */
    g_ticklog.npc_tile_plus1[slot] = coord + 1;
    g_ticklog.npc_generation[slot] = npc->generation;
    /* The angle the client's add will carry: `face_dir` through the client's
     * turn table (NPC_INFO's 3-bit direction), so it reads beside RSProx's
     * `[add] ... angle=`. */
    {
        static int const k_dir_angle[8] = { 768, 1024, 1280, 512, 1536, 256, 0, 1792 };
        ticklog_push(TORIRSSERVER_TICKLOG_NPC_SPAWN, slot, npc->type, coord,
                     k_dir_angle[npc->face_dir & 7], 0, 0, NULL);
    }
}

void
ToriRSServer_TicklogNpcDeath(
    const struct ToriRSServer* srv,
    int slot)
{
    const struct ToriRSServerNpc* npc;

    if( !ticklog_on_for(srv) )
        return;
    assert(slot >= 0);
    assert(slot < TORIRSSERVER_NPC_MAX);
    npc = &srv->npcs[slot];
    ticklog_push(TORIRSSERVER_TICKLOG_NPC_DEATH, slot, npc->type,
                 ToriRSServer_CoordPack(npc->level, npc->x, npc->z), 0, 0, 0, NULL);
}

void
ToriRSServer_TicklogNpcFree(
    const struct ToriRSServer* srv,
    int slot)
{
    const struct ToriRSServerNpc* npc;

    if( !ticklog_on_for(srv) )
        return;
    assert(slot >= 0);
    assert(slot < TORIRSSERVER_NPC_MAX);
    npc = &srv->npcs[slot];
    g_ticklog.npc_tile_plus1[slot] = 0;
    ticklog_push(TORIRSSERVER_TICKLOG_NPC_FREE, slot, npc->type,
                 ToriRSServer_CoordPack(npc->level, npc->x, npc->z), 0, 0, 0, NULL);
}

void
ToriRSServer_TicklogNpcFace(
    const struct ToriRSServerNpc* npc,
    int x,
    int z)
{
    int slot;

    if( !g_ticklog.srv )
        return;
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_NPC_FACE, slot, npc->type, x, z, 0, 0, NULL);
}

void
ToriRSServer_TicklogNpcFaceAdd(
    const struct ToriRSServerNpc* npc,
    int x,
    int z)
{
    /* NPC_INFO is encoded per viewer; the block is the npc's. */
    static int s_last_tick_plus1[TORIRSSERVER_NPC_MAX];
    int slot;

    if( !g_ticklog.srv )
        return;
    assert(npc);
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    if( s_last_tick_plus1[slot] == g_ticklog.srv->tick + 1 )
        return;
    s_last_tick_plus1[slot] = g_ticklog.srv->tick + 1;
    ticklog_write_side(TORIRSSERVER_TICKLOG_NPC_FACE, slot, npc->type, x, z, 0, 0, 0, "");
}

void
ToriRSServer_TicklogNpcRetype(
    const struct ToriRSServerNpc* npc,
    int from_type,
    int to_type,
    int duration)
{
    int slot;

    if( !g_ticklog.srv )
        return;
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_NPC_RETYPE, slot, from_type, to_type, duration, 0, 0, NULL);
}

void
ToriRSServer_TicklogLocSet(
    const struct ToriRSServer* srv,
    int coord,
    int loc_id,
    int shape,
    int angle,
    int kind)
{
    if( !ticklog_on_for(srv) )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_LOC_SET, coord, loc_id, shape, angle, kind, 0, NULL);
}

void
ToriRSServer_TicklogObjAdd(
    const struct ToriRSServer* srv,
    int coord,
    int obj_id,
    int count,
    int duration,
    int receiver_pid)
{
    if( !ticklog_on_for(srv) )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_OBJ_ADD, coord, obj_id, count, receiver_pid, duration, 0,
                 NULL);
}

/*
 * The audio rows. One row per packet per player: a sound is a per-player
 * SYNTH_SOUND, so an area sound heard by three players is three rows with the
 * same tick, id and source tile. Called only where the packet is actually
 * sent (a negative "no sound" id never reaches here), so a row is exactly
 * what the player's client was told to play.
 */
void
ToriRSServer_TicklogSound(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int sound,
    int loops,
    int delay,
    int source,
    int coord,
    int radius,
    int npc_slot)
{
    char label[TORIRSSERVER_TICKLOG_LABEL_MAX];

    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    assert(source >= 0);
    assert(source < TORIRSSERVER_TICKLOG_SOUND_SOURCE_COUNT);
    if( source == TORIRSSERVER_TICKLOG_SOUND_NPC )
    {
        assert(npc_slot >= 0);
        assert(npc_slot < TORIRSSERVER_NPC_MAX);
        snprintf(label, sizeof(label), "npc %d %d", npc_slot, srv->npcs[npc_slot].type);
    }
    else
        snprintf(label, sizeof(label), "%s", k_sound_source_names[source]);
    ticklog_push(TORIRSSERVER_TICKLOG_SOUND, player->pid, sound, loops, delay, coord, radius,
                 label);
}

void
ToriRSServer_TicklogSoundArea(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int sound,
    int loops,
    int delay,
    int coord,
    int radius,
    int drop_off)
{
    char label[TORIRSSERVER_TICKLOG_LABEL_MAX];

    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    if( drop_off > 0 )
        snprintf(label, sizeof(label), "%s size=%d", k_sound_source_names[TORIRSSERVER_TICKLOG_SOUND_AREA],
                 drop_off);
    else
        snprintf(label, sizeof(label), "%s", k_sound_source_names[TORIRSSERVER_TICKLOG_SOUND_AREA]);
    ticklog_push(TORIRSSERVER_TICKLOG_SOUND, player->pid, sound, loops, delay, coord, radius,
                 label);
}

void
ToriRSServer_TicklogMusic(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int track,
    int source)
{
    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    assert(source >= 0);
    assert(source < TORIRSSERVER_TICKLOG_MUSIC_SOURCE_COUNT);
    ticklog_push(TORIRSSERVER_TICKLOG_MUSIC, player->pid, track, player->music_envelope[0],
                 player->music_envelope[1], player->music_envelope[2], player->music_envelope[3],
                 k_music_source_names[source]);
}

void
ToriRSServer_TicklogJingle(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int jingle,
    int length_ms)
{
    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    ticklog_push(TORIRSSERVER_TICKLOG_JINGLE, player->pid, jingle, length_ms, 0, 0, 0, "script");
}

/*
 * The presentation rows. Each is recorded where the mask or zone packet is
 * written, so a row is what the client was told: a player animation only once
 * it has won the priority gate (a refused one changes nothing on the wire), a
 * player graphic and a loc animation on every send (neither has a gate), an
 * npc's line as the SAY mask carries it. Bloat's stun graphic on the player,
 * Sotetseg's and Xarpus's loc loops and Xarpus's screech are these kinds.
 */
void
ToriRSServer_TicklogPlayerAnim(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int seq_id,
    int delay)
{
    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    ticklog_push(TORIRSSERVER_TICKLOG_PLAYER_ANIM, player->pid, seq_id, delay, 0, 0, 0, NULL);
}

void
ToriRSServer_TicklogPlayerSpotanim(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int spotanim,
    int height,
    int delay,
    int spot_slot)
{
    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    ticklog_push(TORIRSSERVER_TICKLOG_PLAYER_SPOTANIM, player->pid, spotanim, height, delay,
                 spot_slot, 0, NULL);
}

void
ToriRSServer_TicklogLocAnim(
    const struct ToriRSServer* srv,
    int coord,
    int loc_id,
    int shape,
    int angle,
    int seq_id)
{
    if( !ticklog_on_for(srv) )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_LOC_ANIM, coord, loc_id, shape, angle, seq_id, 0, NULL);
}

void
ToriRSServer_TicklogNpcSay(
    const struct ToriRSServerNpc* npc,
    char const* text)
{
    int slot;

    if( !g_ticklog.srv )
        return;
    assert(npc);
    assert(text);
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_NPC_SAY, slot, npc->type,
                 ToriRSServer_CoordPack(npc->level, npc->x, npc->z), 0, 0, 0, text);
}

/*
 * An npc GAINED hitpoints (raid loop seam9): `npc_statheal` or `npc_statadd`
 * on hitpoints, recorded only when the level actually rose, so a heal that a
 * full npc's clamp ate is no row. The HIT_NPC row's mirror -- a hit is damage
 * dealt, this is damage taken back -- and the label names the script whose
 * opcode did it (the Maiden's blood-spawn absorb, Verzik's Athanatos), which is
 * the "source" a tick ledger needs to tell one heal from another.
 */
void
ToriRSServer_TicklogNpcHeal(
    const struct ToriRSServerNpc* npc,
    int gained,
    int after,
    int base,
    char const* source)
{
    int slot;

    if( !g_ticklog.srv )
        return;
    assert(npc);
    assert(source);
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    ticklog_push(TORIRSSERVER_TICKLOG_NPC_HEAL, slot, npc->type, gained, after, base, 0, source);
}

/* NPC_TILE rows are for the encounter, not the world: the roster stands a
 * thousand wandering npcs up, and a row for each of their steps would bury the
 * room's dozen. An npc further than this from every player is not in anyone's
 * room (the largest raid room, Verzik's, spans 32 tiles). */
#define TICKLOG_NPC_TILE_RADIUS 32

static int
ticklog_near_a_player(
    const struct ToriRSServer* srv,
    int x,
    int z)
{
    for( int pid = 0; pid < srv->player_count; pid++ )
    {
        const struct ToriRSServerPlayer* player = &srv->players[pid];
        int dx;
        int dz;

        if( !player->active )
            continue;
        dx = x - player->x;
        dz = z - player->z;
        if( dx < 0 )
            dx = -dx;
        if( dz < 0 )
            dz = -dz;
        if( dx <= TICKLOG_NPC_TILE_RADIUS && dz <= TICKLOG_NPC_TILE_RADIUS )
            return 1;
    }
    return 0;
}

/* A player varp by its content symbol, or -1 when the pack does not name it. */
static int
ticklog_player_varp(
    const struct ToriRSServerPlayer* player,
    int varp)
{
    assert(player);
    if( ToriRSServer_VarpSlot(varp) < 0 )
        return -1;
    return ToriRSServer_Varp(player, varp);
}

/* The RAIDER row: what Blert's PLAYER_UPDATE carries, from the server's own
 * state at the end of the tick (after phase_players). */
static void
ticklog_raider_row(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int prayer_varp,
    int style_varp,
    int spec_varp)
{
    char label[TORIRSSERVER_TICKLOG_LABEL_MAX];
    int target = -1;
    int input;

    assert(srv);
    assert(player);
    assert(player->pid >= 0);
    assert(player->pid < TORIRSSERVER_PLAYER_MAX);
    /* Asserted only: NDEBUG drops the one use. */
    (void)srv;
    if( player->interaction.kind == TORIRSSERVER_INTERACT_NPC )
        target = player->interaction.npc_slot;
    input = player->last_input_tick != g_ticklog.input_seen[player->pid];
    g_ticklog.input_seen[player->pid] = player->last_input_tick;
    /* `energy` / `run`: the run energy (0..TORIRSSERVER_RUN_ENERGY_MAX) and the
     * run orb, so a seat that ran dry and walks shows as such (raid loop: the
     * owner's "are all players running?"). */
    snprintf(label, sizeof(label), "hpmax %d prmax %d head %d input %d tgt %d energy %d run %d%s%s",
             player->stat_level[TORIRSSERVER_STAT_HITPOINTS],
             player->stat_level[TORIRSSERVER_STAT_PRAYER], player->headicons,
             input, target, player->run_energy, player->run_toggle,
             player->ticklog_note[0] ? " state=" : "", player->ticklog_note);
    ticklog_write_side(TORIRSSERVER_TICKLOG_RAIDER, player->pid,
                       player->stat_boosted[TORIRSSERVER_STAT_HITPOINTS],
                       player->stat_boosted[TORIRSSERVER_STAT_PRAYER],
                       ticklog_player_varp(player, prayer_varp),
                       player->worn[TORIRSSERVER_WEAR_WEAPON].obj_id,
                       ticklog_player_varp(player, style_varp),
                       ticklog_player_varp(player, spec_varp), label);
}

void
ToriRSServer_TicklogInput(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int trigger,
    int type,
    int npc_slot,
    char const* label)
{
    assert(srv);
    assert(player);
    assert(label);
    if( !ticklog_on_for(srv) )
        return;
    ticklog_write_side(TORIRSSERVER_TICKLOG_INPUT, player->pid, trigger, type, npc_slot, 0, 0, 0,
                       label);
}

void
ToriRSServer_TicklogConsume(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int obj,
    int op,
    int hitpoints_before,
    int prayer_before,
    char const* label)
{
    assert(srv);
    assert(player);
    assert(label);
    if( !ticklog_on_for(srv) )
        return;
    ticklog_write_side(TORIRSSERVER_TICKLOG_CONSUME, player->pid, obj, op, hitpoints_before,
                       player->stat_boosted[TORIRSSERVER_STAT_HITPOINTS], prayer_before,
                       player->stat_boosted[TORIRSSERVER_STAT_PRAYER], label);
}

static uint32_t
digest_add(uint32_t hash, uint32_t v)
{
    return (hash ^ v) * 16777619u;
}

/* The digest row: see TORIRSSERVER_TICKLOG_DIGEST. Scoped to the RAID: the
 * npcs within DIGEST_RADIUS of pid 0 and pid 0's instance, because the
 * world's ambient npcs wander on their own clocks from boot and two runs
 * that enter the raid on different absolute ticks differ in them forever
 * without it meaning anything. The varp rows name what the players' varp
 * column hashes. */
#define DIGEST_RADIUS 48
/* Sparse, like the players' own varps: a dense shadow was 38 KB per pid
 * whether or not a log ever ran. Freed by ToriRSServer_TicklogDisable. */
static struct ToriRSServerVarps g_varp_shadow[TORIRSSERVER_PLAYER_MAX];
static int g_varp_shadow_seeded[TORIRSSERVER_PLAYER_MAX];

static void
ticklog_varp_shadow_free(void)
{
    for( int pid = 0; pid < TORIRSSERVER_PLAYER_MAX; pid++ )
    {
        ToriRSServer_VarpsFree(&g_varp_shadow[pid]);
        g_varp_shadow_seeded[pid] = 0;
    }
}
#define NPC_STATE_FIELDS 10
#define PLAYER_STATE_FIELDS 6
static int32_t g_npc_shadow[TORIRSSERVER_NPC_MAX][NPC_STATE_FIELDS];
static int g_npc_shadow_seeded[TORIRSSERVER_NPC_MAX];
static int32_t g_player_shadow[TORIRSSERVER_PLAYER_MAX][PLAYER_STATE_FIELDS];
static int g_player_shadow_seeded[TORIRSSERVER_PLAYER_MAX];

/* TORIRSSERVER_TICKLOG_SEED=1: the seed logs every nonzero value too, so two
 * runs whose digests part on a field that never CHANGES in the log (a varp
 * that held a different value before the log began) name it. Off by default:
 * graders read these kinds. */
static int
ticklog_seed_rows_on(void)
{
    static int on = -1;
    if( on < 0 )
    {
        char const* e = getenv("TORIRSSERVER_TICKLOG_SEED");
        on = e && e[0] && e[0] != '0';
    }
    return on;
}

static void
shadow_rows(int kind, int who, int32_t* shadow, int* seeded, const int32_t* now, int n)
{
    for( int i = 0; i < n; i++ )
    {
        if( *seeded ? shadow[i] != now[i] : (now[i] != 0 && ticklog_seed_rows_on()) )
            ticklog_push_row(kind, who, i, now[i], 0, 0, 0, 0, NULL);
        shadow[i] = now[i];
    }
    *seeded = 1;
}

static void
ticklog_digest(struct ToriRSServer* srv)
{
    uint32_t a = 2166136261u, b = 2166136261u, c = 2166136261u, d = 2166136261u;
    uint32_t e, f = 2166136261u, g = 2166136261u;
    int px = 0, pz = 0, plevel = 0;

    for( int pid = 0; pid < srv->player_count; pid++ )
    {
        const struct ToriRSServerPlayer* p = &srv->players[pid];
        if( !p->active )
            continue;
        if( pid == 0 )
        {
            px = p->x;
            pz = p->z;
            plevel = p->level;
        }
        a = digest_add(a, (uint32_t)pid);
        a = digest_add(a, (uint32_t)p->x);
        a = digest_add(a, (uint32_t)p->z);
        a = digest_add(a, (uint32_t)p->level);
        a = digest_add(a, (uint32_t)p->hitpoints);
        a = digest_add(a, (uint32_t)p->run_energy);
        a = digest_add(a, (uint32_t)p->waypoint_index);
        a = digest_add(a, (uint32_t)p->face_x);
        a = digest_add(a, (uint32_t)p->face_z);
        a = digest_add(a, (uint32_t)p->combat_target);
        a = digest_add(a, (uint32_t)p->attack_clock);
        assert(pid < TORIRSSERVER_PLAYER_MAX);
        {
            int32_t now[PLAYER_STATE_FIELDS] = { p->waypoint_index, p->face_x, p->face_z,
                                                 p->combat_target, p->attack_clock, p->run_energy };
            shadow_rows(TORIRSSERVER_TICKLOG_PLAYER_STATE, pid, g_player_shadow[pid],
                        &g_player_shadow_seeded[pid], now, PLAYER_STATE_FIELDS);
        }
        for( int slot = 0; slot < TORIRSSERVER_VARP_SLOTS; slot++ )
        {
            int const v = ToriRSServer_VarpAtSlot(slot);

            if( v < 0 )
                continue;
            /* The clock vars move every tick (player_clock_vars): a row only
             * when something else in the word does (busy, in varp 3077). */
            uint32_t const clock_bits = ticklog_varp_clock_bits(v);

            int32_t const value = ToriRSServer_Varp(p, v);
            int32_t const was = ToriRSServer_VarpsGet(&g_varp_shadow[pid], v);

            b = digest_add(b, (uint32_t)value);
            if( g_varp_shadow_seeded[pid]
                    ? ((uint32_t)was & ~clock_bits) != ((uint32_t)value & ~clock_bits)
                    : (((uint32_t)value & ~clock_bits) != 0 && ticklog_seed_rows_on()) )
                ticklog_push_row(TORIRSSERVER_TICKLOG_VARP, pid, v, value, 0, 0, 0, 0,
                                 ticklog_varp_name(v));
            if( was != value )
                ToriRSServer_VarpsPut(&g_varp_shadow[pid], v, value);
        }
        g_varp_shadow_seeded[pid] = 1;
        g = digest_add(g, p->random.engine);
        g = digest_add(g, (uint32_t)p->random.script);
        g = digest_add(g, (uint32_t)(p->random.script >> 32));
        g = digest_add(g, p->random.seeded);
    }
    for( int slot = 0; slot < TORIRSSERVER_NPC_MAX; slot++ )
    {
        const struct ToriRSServerNpc* n = &srv->npcs[slot];
        int dx, dz;
        if( !n->active )
            continue;
        dx = n->x - px;
        dz = n->z - pz;
        if( dx < 0 )
            dx = -dx;
        if( dz < 0 )
            dz = -dz;
        if( dx > DIGEST_RADIUS || dz > DIGEST_RADIUS || n->level != plevel )
            continue;
        c = digest_add(c, (uint32_t)slot);
        c = digest_add(c, (uint32_t)n->type);
        c = digest_add(c, (uint32_t)n->x);
        c = digest_add(c, (uint32_t)n->z);
        c = digest_add(c, (uint32_t)n->hitpoints);
        c = digest_add(c, (uint32_t)n->mode);
        c = digest_add(c, (uint32_t)n->waypoint_index);
        c = digest_add(c, (uint32_t)n->stuck_counter);
        c = digest_add(c, (uint32_t)n->face_entity);
        c = digest_add(c, (uint32_t)n->face_x);
        c = digest_add(c, (uint32_t)n->face_z);
        c = digest_add(c, (uint32_t)n->combat_target);
        c = digest_add(c, (uint32_t)n->attack_clock);
        c = digest_add(c, (uint32_t)n->timer_clock);
        c = digest_add(c, (uint32_t)n->frozen_ticks);
        c = digest_add(c, (uint32_t)n->death_tick);
        {
            int32_t now[NPC_STATE_FIELDS] = { n->mode, n->waypoint_index, n->stuck_counter,
                                              n->face_entity, n->face_x, n->face_z,
                                              n->combat_target, n->attack_clock,
                                              n->timer_clock, n->frozen_ticks };
            shadow_rows(TORIRSSERVER_TICKLOG_NPC_STATE, slot, g_npc_shadow[slot],
                        &g_npc_shadow_seeded[slot], now, NPC_STATE_FIELDS);
        }
        for( int v = 0; v < TORIRSSERVER_NPC_VAR_MAX; v++ )
            c = digest_add(c, (uint32_t)n->script_vars[v]);
        d = digest_add(d, n->random.engine);
        d = digest_add(d, (uint32_t)n->random.script);
        d = digest_add(d, (uint32_t)(n->random.script >> 32));
        d = digest_add(d, n->random.seeded);
    }
    e = ToriRSServer_MapInstanceVarsDigest(2166136261u, ToriRSServer_MapInstanceFind(px, pz));
    for( int dz = -20; dz <= 20; dz++ )
        for( int dx = -20; dx <= 20; dx++ )
            f = digest_add(f, (uint32_t)ToriRSServer_SceneCollisionFlagsAt(plevel, px + dx, pz + dz));
    ticklog_push_row(TORIRSSERVER_TICKLOG_DIGEST, (int)a, (int)b, (int)c, (int)d, (int)e, (int)f,
                     (int)g, NULL);
}

/* The NPC_INFO blocks no other row carries, from the masks the encoder sends
 * them by (FILE-ONLY: TORIRSSERVER_TICKLOG_NPC_INFO). */
static void
ticklog_npc_info(
    const struct ToriRSServerNpc* npc,
    int slot)
{
    static int const k_dir_angle[8] = { 768, 1024, 1280, 512, 1536, 256, 0, 1792 };
    char label[64];

    if( g_ticklog.npc_info_gen_plus1[slot] != (uint32_t)npc->generation + 1 )
    {
        g_ticklog.npc_info_gen_plus1[slot] = (uint32_t)npc->generation + 1;
        ticklog_write_side(TORIRSSERVER_TICKLOG_NPC_INFO, slot, npc->type, 1,
                           k_dir_angle[npc->face_dir & 7], 0, 0, 0, "spawnangle");
    }
    if( npc->masks & TORIRSSERVER_NMASK_OPS )
        ticklog_write_side(TORIRSSERVER_TICKLOG_NPC_INFO, slot, npc->type, 2, npc->ops_hidden, 0,
                           0, 0, "ops");
    if( npc->masks & TORIRSSERVER_NMASK_LEVEL )
        ticklog_write_side(TORIRSSERVER_TICKLOG_NPC_INFO, slot, npc->type, 3, npc->level_override,
                           0, 0, 0, "level");
    if( npc->masks & TORIRSSERVER_NMASK_TRANSPARENCY )
        ticklog_write_side(TORIRSSERVER_TICKLOG_NPC_INFO, slot, npc->type, 4,
                           (npc->transparency_start_cycle << 16) | npc->transparency_end_cycle,
                           npc->transparency_from, npc->transparency_to, 0, "transparency");
    if( npc->masks & TORIRSSERVER_NMASK_EXACT_MOVE )
    {
        snprintf(label, sizeof(label), "exactmove %d %d %d", npc->exact_delay1, npc->exact_delay2,
                 npc->exact_direction);
        ticklog_write_side(TORIRSSERVER_TICKLOG_NPC_INFO, slot, npc->type, 5, npc->exact_dx1,
                           npc->exact_dz1, npc->exact_dx2, npc->exact_dz2, label);
    }
    if( npc->masks & TORIRSSERVER_NMASK_TIMED_BAR )
        ticklog_write_side(TORIRSSERVER_TICKLOG_NPC_INFO, slot, npc->type, 6, npc->timed_bar_type,
                           npc->timed_bar_start_fill, npc->timed_bar_end_fill,
                           npc->timed_bar_end_cycle, "timedbar");
    if( npc->masks & TORIRSSERVER_NMASK_BAS )
        ticklog_write_side(TORIRSSERVER_TICKLOG_NPC_INFO, slot, npc->type, 7,
                           npc->bas_ready_set ? npc->bas_ready : -1,
                           npc->bas_walk_set ? npc->bas_walk : -1, 0, 0, "bas");
}

void
ToriRSServer_TicklogTickEnd(struct ToriRSServer* srv)
{
    int prayer_varp;
    int style_varp;
    int spec_varp;

    assert(srv);
    if( !ticklog_on_for(srv) )
        return;
    ticklog_digest(srv);
    for( int pid = 0; pid < srv->player_count; pid++ )
    {
        const struct ToriRSServerPlayer* player = &srv->players[pid];

        if( !player->active )
            continue;
        ticklog_push(TORIRSSERVER_TICKLOG_PLAYER_TILE, player->pid, player->x, player->z,
                     player->level, 0, 0, NULL);
    }
    for( int slot = 0; slot < srv->npc_slot_max && slot < TORIRSSERVER_NPC_MAX; slot++ )
    {
        const struct ToriRSServerNpc* npc = &srv->npcs[slot];
        int32_t now;

        if( !npc->active )
            continue;
        if( !ticklog_near_a_player(srv, npc->x, npc->z) )
            continue;
        /* An entity face (or its reset, -1) as the tick sends it: x = -1,
         * z = the face target. `npc_facesquare` logs its own coord row from
         * the script; a mode's face onto its target and its clear land only
         * here (Ocellus's `[facing] type=reset`, 4301 [917]). */
        if( npc->masks & TORIRSSERVER_NMASK_FACE_ENTITY )
            ticklog_push(TORIRSSERVER_TICKLOG_NPC_FACE, slot, npc->type, -1, npc->face_entity,
                         0, 0, NULL);
        ticklog_npc_info(npc, slot);
        /* An angle turn: x = -2, z = the angle (`npc_faceangle`). */
        if( npc->masks & TORIRSSERVER_NMASK_FACE_ANGLE )
            ticklog_push(TORIRSSERVER_TICKLOG_NPC_FACE, slot, npc->type, -2, npc->face_angle,
                         npc->face_angle_instant, 0, NULL);
        now = ToriRSServer_CoordPack(npc->level, npc->x, npc->z) + 1;
        if( g_ticklog.npc_tile_plus1[slot] == now &&
            g_ticklog.npc_generation[slot] == npc->generation )
            continue;
        g_ticklog.npc_tile_plus1[slot] = now;
        g_ticklog.npc_generation[slot] = npc->generation;
        /* f = the footprint, for a reader's reach test (raid_report.py). */
        ticklog_push(TORIRSSERVER_TICKLOG_NPC_TILE, slot, npc->x, npc->z, npc->level, npc->type,
                     npc->size, NULL);
    }
    /* LAST, after the tick's real rows, so a reader that skips the file-only
     * kinds sees the old file. The varps are resolved per tick: the content
     * tree loads after the world (torirs_server_world.c attack_style_varp). */
    prayer_varp = ToriRSServer_WorldVarp("varp83_prayer0");
    style_varp = ToriRSServer_WorldVarp("varp43_com_mode");
    spec_varp = ToriRSServer_WorldVarp("varp300_sa_energy");
    for( int pid = 0; pid < srv->player_count; pid++ )
    {
        const struct ToriRSServerPlayer* player = &srv->players[pid];

        if( !player->active )
            continue;
        ticklog_raider_row(srv, player, prayer_varp, style_varp, spec_varp);
    }
    if( g_ticklog.out )
        fflush(g_ticklog.out);
}

void
ToriRSServer_TicklogSetDealerNpc(int slot)
{
    g_ticklog.dealer_npc = slot;
}

void
ToriRSServer_TicklogSetHitSource(char const* script_name)
{
    g_ticklog.hit_source = script_name;
}

void
ToriRSServer_TicklogHealPlayer(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int amount,
    int hitsplat,
    int fill,
    char const* source)
{
    if( !ticklog_on_for(srv) )
        return;
    assert(player);
    assert(source);
    ticklog_push(TORIRSSERVER_TICKLOG_HEAL_PLAYER, player->pid, amount, hitsplat, fill, 0, 0, source);
}

/*
 * The room HUD against the overhead bar, one row per boss HUD push. FILE-ONLY
 * (no serial moves; see ticklog_write_side). The raid gate reads these rows
 * and fails a room whose two bars ever disagree (tools/quest_gate/gate.py).
 */
void
ToriRSServer_TicklogHudbar(
    const struct ToriRSServerNpc* npc,
    int hud_fill,
    int head_fill,
    int width,
    int hud_cur,
    int hud_max)
{
    char label[64];
    int slot;

    if( !g_ticklog.srv )
        return;
    assert(npc);
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    snprintf(label, sizeof(label), "hud %d/%d reserve %d", hud_cur, hud_max,
             npc->headbar_reserve);
    ticklog_write_side(TORIRSSERVER_TICKLOG_HUDBAR, slot, npc->type, hud_fill, head_fill, width,
                       npc->hitpoints, npc->max_hitpoints, label);
}

void
ToriRSServer_TicklogNpcHeadbar(
    const struct ToriRSServerNpc* npc,
    int headbar,
    int fill,
    int width)
{
    /* One row per npc per tick: NPC_INFO is encoded per viewer, and the bar
     * is the npc's, not the viewer's. */
    static int s_last_tick_plus1[TORIRSSERVER_NPC_MAX];
    int slot;

    if( !g_ticklog.srv )
        return;
    assert(npc);
    slot = ticklog_npc_slot(npc);
    if( slot < 0 )
        return;
    if( s_last_tick_plus1[slot] == g_ticklog.srv->tick + 1 )
        return;
    s_last_tick_plus1[slot] = g_ticklog.srv->tick + 1;
    ticklog_write_side(TORIRSSERVER_TICKLOG_NPC_HEADBAR, slot, npc->type, headbar, fill, width, 0, 0,
                       "");
}
