/*
 * ToriRSServer_Pack — check the content tree against the cache. A validator, only:
 *
 *   make -C src torirsserver-pack
 *   src/build/ToriRSServer_Pack --check-only
 *
 * Why this exists: every id in the tree came from OpenRune's gameval table,
 * whose cache is revision 235.10, and the mock runs against 230. An id that
 * moved between the two does not fail loudly — it resolves to a *different*
 * npc, which spawns and fights and looks entirely plausible. `npcs.goblin` is
 * the worked example: id 3028 at both revisions, while the mock's old roster
 * used 655, which cache.osrs230 also calls "Goblin" and OpenRune calls
 * `goblin_red_soldier_2`. Two monsters, one display name, and nothing but a
 * check to tell them apart.
 *
 * So the rule is: the importers state, this validates. A non-zero exit means
 * the tree and the cache disagree.
 *
 * This tool used to also *write* — `--cache-out` baked authored fields into
 * each record's param table in a copied cache. That was the second baker
 * CONTENT_PACK_PLAN.md §5.4 retires: `cachepack pack` now emits the cache
 * projection and the server band from one merged record, driven by
 * `fields/<type>.ini`, so a baker here could only disagree with it. Deleted,
 * not moved; the validator role is the whole tool now.
 */

#include "torirs_server_boot.h"
#include "mem/torirs_mem.h"
#include <assert.h>
#include "rscache_nameids.h"
#include "rscache_packsources.h"
#include "torirs_server.h"
#include "torirs_server_content.h"
#include "torirs_server_db.h"
#include "torirs_server_ids.h"
#include "torirs_server_servpack.h"

#include <rscache.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Reporting                                                           */
/* ------------------------------------------------------------------ */

static int g_errors;
static int g_warnings;
static int g_verbose;

static void
report_error(const char* fmt, ...)
{
    va_list args;

    fprintf(stderr, "  ERROR ");
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
    g_errors++;
}

static void
report_warning(const char* fmt, ...)
{
    va_list args;

    fprintf(stderr, "  warn  ");
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
    g_warnings++;
}

static void
report_info(const char* fmt, ...)
{
    va_list args;

    if( !g_verbose )
        return;
    fprintf(stderr, "        ");
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

/* ------------------------------------------------------------------ */
/* Validation                                                          */
/* ------------------------------------------------------------------ */

/*
 * Is this npc attackable?
 *
 * Duplicated from torirs_server_combat.c rather than linked: pulling that in would
 * drag the whole server — world, scripts, encoders, the socket — into a tool
 * that only reads files. Three lines against a stable cache field is the
 * cheaper coupling, and the selftest asserts the engine's copy separately.
 */
static int
npc_attackable(int npc_type)
{
    const struct ToriRSServerNpcInfo* info = ToriRSServer_NpcInfo(npc_type);

    for( int i = 0; i < 5; i++ )
    {
        if( info->ops[i] && strcmp(info->ops[i], "Attack") == 0 )
            return 1;
    }
    return 0;
}

/** Does this loc's cache record carry an Open-family action? */
static int
loc_has_open_op(
    const struct RSCache_Dat2ConfigLoc* config,
    const char* verb)
{
    assert(config);
    for( int i = 0; i < 5; i++ )
    {
        if( config->actions[i] && strcmp(config->actions[i], verb) == 0 )
            return 1;
    }
    return 0;
}

/*
 * Every npc id the maps spawn, checked against both the cache record and the
 * content block.
 *
 * Driven from the spawn list rather than from the definition list because a
 * definition nothing spawns is inert, while a spawn with no definition is a
 * monster running on engine defaults — the second is worth a line of output and
 * the first is not.
 */
static void
validate_spawns(void)
{
    int npc_count = 0;
    int obj_count = 0;
    const struct ToriRSServerMapNpcSpawn* npcs = ToriRSServer_ContentNpcSpawns(&npc_count);
    const struct ToriRSServerMapObjSpawn* objs = ToriRSServer_ContentObjSpawns(&obj_count);
    int checked[4096];
    int checked_count = 0;

    fprintf(stderr, "spawns: %d npc, %d obj\n", npc_count, obj_count);

    for( int i = 0; i < npc_count; i++ )
    {
        const struct ToriRSServerNpcInfo* info = ToriRSServer_NpcInfo(npcs[i].npc_id);
        const struct ToriRSServerNpcDef* def = ToriRSServer_ContentNpc(npcs[i].npc_id);
        const char* symbol = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_NPC, npcs[i].npc_id);
        int already = 0;

        if( !info->name )
        {
            report_error("npc %d spawned at %d,%d is not in the cache", npcs[i].npc_id,
                         npcs[i].x, npcs[i].z);
            continue;
        }
        for( int j = 0; j < checked_count; j++ )
        {
            if( checked[j] == npcs[i].npc_id )
                already = 1;
        }
        if( already )
            continue;
        if( checked_count < (int)(sizeof(checked) / sizeof(checked[0])) )
            checked[checked_count++] = npcs[i].npc_id;

        if( !symbol )
            report_warning("npc %d (%s) has no symbol in pack/npc.pack", npcs[i].npc_id,
                           info->name);
        if( !def )
        {
            report_warning("npc %d (%s) has no config block — engine defaults apply",
                           npcs[i].npc_id, info->name);
            continue;
        }

        /*
         * The cache's combat level beside the authored hitpoints. Neither
         * derives from the other, so this is not an assertion — it is the one
         * line that makes a transposed block visible, because a level-2 goblin
         * with 75 hitpoints is obviously the huge spider's row.
         */
        report_info("%-18s id %-6d %-16s vislevel %-4d hp %-4d att/str/def %d/%d/%d",
                    symbol ? symbol : "?", npcs[i].npc_id, info->name, info->combat_level,
                    def->hitpoints, def->attack, def->strength, def->defence);

        if( npc_attackable(npcs[i].npc_id) && info->combat_level > 0 &&
            def->hitpoints > info->combat_level * 8 )
            report_warning(
                "%s has %d hitpoints but the cache says combat level %d — "
                "check the block is not transposed",
                symbol ? symbol : info->name, def->hitpoints, info->combat_level);

        /*
         * A spawn whose name belongs to somewhere else.
         *
         * OldSchool's gameval table qualifies most npcs by the content that
         * introduced them, so a roster imported by id rather than by name can
         * end up standing `sos_pest_giantspider1` — Pest Control's level-50
         * one — in the Lumbridge Swamp beside the level-2 `giantspider1`, and
         * nothing says so. That is precisely what it was doing, four times over,
         * until spawns moved to a name-keyed file
         * (docs/archive/2026-07/LOSTCITY_PORT_TRIAGE.md §10.2).
         *
         * The signal is narrow on purpose. A prefix alone means nothing — plenty
         * of variants are legitimately used outside the area they are named for —
         * so this fires only when the *un-prefixed* creature is also spawned in
         * this world. Having both is what says one of them is probably a
         * mis-import. Once God Wars is a real area with its own `.spawn` file,
         * `godwars_goblin2` standing there alone is silent, which is correct.
         *
         * A warning, never an error: it is a prompt to check a second source
         * (LostCity's own roster covers the same ground), not a fact.
         */
        if( symbol )
        {
            static const char* const k_area_prefixes[] = {
                "sos_pest_", "sos_fam_", "poh_", "godwars_", "barrows_",
                "raids_", "nightmare_", "dragonslayer_", "slayer_",
            };

            for( size_t k = 0; k < sizeof(k_area_prefixes) / sizeof(k_area_prefixes[0]); k++ )
            {
                size_t length = strlen(k_area_prefixes[k]);
                const char* base;
                int base_id;

                if( strncmp(symbol, k_area_prefixes[k], length) != 0 )
                    continue;
                base = symbol + length;
                base_id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_NPC, base);
                if( base_id < 0 )
                    break;
                for( int j = 0; j < npc_count; j++ )
                {
                    if( npcs[j].npc_id != base_id )
                        continue;
                    report_warning(
                        "%s is spawned here and so is `%s` — a name qualified by "
                        "another content area beside the plain one is usually an "
                        "id-imported roster; check both against a second source",
                        symbol, base);
                    break;
                }
                break;
            }
        }
    }

    for( int i = 0; i < obj_count; i++ )
    {
        if( !ToriRSServer_ObjInfo(objs[i].obj_id)->name )
            report_error("obj %d spawned at %d,%d is not in the cache", objs[i].obj_id,
                         objs[i].x, objs[i].z);
    }
}

/*
 * Equipment requirements.
 *
 * The table is merged from two sources that disagree — cache.osrs239's own
 * params 434/436 + 435/437, and `skill_combat/osrs243/equipment.obj` imported
 * from Kronos — so what this checks is not "is it there" but "is it *sane*",
 * which for a requirement means four things:
 *
 *   - the skill is one the wire has (0..22),
 *   - the level is 1..99,
 *   - the obj it gates is actually wearable, because a requirement on something
 *     you cannot equip can never fire and is therefore a mis-typed symbol,
 *   - and the ladder still climbs. A scimitar ladder that reads 5/10/20/30/40/60
 *     is the one line of this report worth reading at a glance; a source swapped
 *     for a worse one shows up as a number out of order rather than as silence.
 *
 * The numbers were transcribed from a Kronos dump once and are authored now;
 * docs/archive/2026-07/torirs_server_content.md §5 for why neither source is trusted alone.
 */
static void
validate_requirements(void)
{
    /* The ladders. Every one of these is an OldSchool value nobody should be
     * able to change by accident, and they span both sources: steel through
     * adamant come from the overlay, rune and dragon from the cache. */
    static const struct
    {
        const char* symbol;
        int stat;
        int level;
    } k_expect[] = {
        { "bronze_scimitar", -1, 0 },  /* no requirement at all */
        { "iron_scimitar", -1, 0 },
        { "steel_scimitar", TORIRSSERVER_STAT_ATTACK, 5 },
        { "black_scimitar", TORIRSSERVER_STAT_ATTACK, 10 },
        { "mithril_scimitar", TORIRSSERVER_STAT_ATTACK, 20 },
        { "adamant_scimitar", TORIRSSERVER_STAT_ATTACK, 30 },
        { "rune_scimitar", TORIRSSERVER_STAT_ATTACK, 40 },
        { "dragon_scimitar", TORIRSSERVER_STAT_ATTACK, 60 },
        { "rune_platebody", TORIRSSERVER_STAT_DEFENCE, 40 },
        { "abyssal_whip", TORIRSSERVER_STAT_ATTACK, 70 },
        { "magic_shortbow", TORIRSSERVER_STAT_RANGED, 50 },
    };
    int total = 0;
    int from_cache = 0;
    int checked = 0;

    ToriRSServer_ObjRequireCounts(&total, &from_cache);
    fprintf(stderr, "equipment requirements\n");

    for( int obj_id = 0; obj_id < 40000; obj_id++ )
    {
        const struct ToriRSServerObjRequire* require = ToriRSServer_ObjRequire(obj_id);
        const struct ToriRSServerObjInfo* info;

        if( !require )
            continue;
        checked++;
        info = ToriRSServer_ObjInfo(obj_id);
        if( info->wearpos < 0 )
            report_error("obj %d (%s) has an equip requirement but cannot be worn",
                         obj_id, info->name ? info->name : "?");
        for( int i = 0; i < require->count; i++ )
        {
            if( require->req[i].stat < 0 || require->req[i].stat >= TORIRSSERVER_STAT_COUNT )
                report_error("obj %d (%s) requires skill %d, which is not a skill", obj_id,
                             info->name ? info->name : "?", require->req[i].stat);
            if( require->req[i].level < 1 || require->req[i].level > 99 )
                report_error("obj %d (%s) requires level %d", obj_id,
                             info->name ? info->name : "?", require->req[i].level);
        }
    }

    for( size_t i = 0; i < sizeof(k_expect) / sizeof(k_expect[0]); i++ )
    {
        int obj_id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_OBJ, k_expect[i].symbol);
        const struct ToriRSServerObjRequire* require;
        int found = 0;

        if( obj_id < 0 )
        {
            report_error("%s is not in pack/obj.pack", k_expect[i].symbol);
            continue;
        }
        require = ToriRSServer_ObjRequire(obj_id);
        if( k_expect[i].stat < 0 )
        {
            if( require )
                report_error("%s should have no requirement, has %d", k_expect[i].symbol,
                             require->count);
            continue;
        }
        if( !require )
        {
            report_error("%s should require %d in skill %d, has no requirement",
                         k_expect[i].symbol, k_expect[i].level, k_expect[i].stat);
            continue;
        }
        for( int r = 0; r < require->count; r++ )
        {
            if( require->req[r].stat != k_expect[i].stat )
                continue;
            found = 1;
            if( require->req[r].level != k_expect[i].level )
                report_error("%s requires level %d in skill %d, expected %d",
                             k_expect[i].symbol, require->req[r].level, k_expect[i].stat,
                             k_expect[i].level);
        }
        if( !found )
            report_error("%s does not require skill %d at all", k_expect[i].symbol,
                         k_expect[i].stat);
    }

    report_info("%d objs carry a requirement — %d out of the cache's own params, %d "
                "added or corrected by the .obj overlay",
                total, from_cache, total - from_cache);
    fprintf(stderr, "        %d requirement rows checked, %zu ladder values pinned\n", checked,
            sizeof(k_expect) / sizeof(k_expect[0]));
}

/*
 * Every name in `pack/<rev>/category.pack` names something.
 *
 * `category` is the tree's one *derived* namespace: LostCity never authors it,
 * it regenerates the table by crawling the `category=` key out of every
 * `.npc`/`.loc`/`.obj` (CONTENT_ARCHITECTURE.md §2.1, and `CategoryType.ts` says
 * so in a sentence). Here most ids are the cache's — npc config opcode 18, obj
 * opcode 94, loc opcode 61 — so the crawl only attaches a name, and every line
 * below the base is therefore a *claim* that this cache groups something under
 * that id.
 *
 * A claim nothing carries is the failure this rule is for, and it is invisible
 * everywhere else. A category is a trigger *subject*: `[ai_queue3,_bank_teller]`
 * with `bank_teller` naming an id no record holds compiles, loads, resolves,
 * reports nothing at any verbosity and simply never fires. There is no wrong
 * behaviour to notice — a whole drop table just does not exist. The same line
 * with the name misspelled fails loudly at compile time, so the *typo* is the
 * safe case and the plausible-but-empty id is not.
 *
 * Deliberately not an obj-only or npc-only check: the three domains share one id
 * space (21 ids in this cache are carried by both obj and npc records, 9 by both
 * loc and npc, 3 by both loc and obj), so "carried by nothing at all" is the only
 * form of the question that has a stable answer. The report prints the split,
 * because which side carries a name is what the next person needs and re-deriving
 * it costs a scan.
 *
 * **The loc arm is new (2026-08-02) and it is not merely completeness.** A loc's
 * category was unreadable in this tree until then — the linked decoder consumed
 * config opcode 61 and dropped the value — so a name that only loc records carry
 * would have been reported as carried by nothing and the check would have been
 * *wrong*, not incomplete. It is 8,407 records across 712 ids.
 *
 * ## Two id authorities, two rules
 *
 * A category is the cache's or ours, and the rule differs:
 *
 *   the cache's      the name is a claim about a cache record and the evidence
 *                    is a record carrying it;
 *   ours             (named in a `category.names` table) no cache record
 *                    can carry it, and the evidence is an authored config block
 *                    *stating* it.
 *
 * Both rules catch the same failure and it is the one that hides: a category is a
 * trigger *subject*, so `[oploc1,_door_closed]` where `door_closed` names an id
 * nothing carries compiles, loads, resolves, reports nothing at any verbosity and
 * simply never fires. There is no wrong behaviour to notice — a whole door table
 * just does not exist. The same line with the name misspelled fails loudly at
 * compile time, so the *typo* is the safe case and the plausible-but-empty id is
 * not.
 *
 * Note what the second rule does NOT do: it does not require the name to be
 * ours *because* the members are authored. `ToriRSServer_LocCategoryMembers`
 * counts the overlay and the cache together, so an authored `.loc` block that
 * restates a cache id is counted once and lands in the first rule, correctly.
 */
static void
validate_categories(const char* content_dir)
{
    int total = ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_CATEGORY, -1, NULL, NULL);
    int obj_named = 0;
    int npc_named = 0;
    int loc_named = 0;
    int shared = 0;

    (void)content_dir;

    fprintf(stderr, "categories\n");
    for( int i = 0; i < total; i++ )
    {
        int id = -1;
        const char* name = NULL;
        int objs;
        int npcs;
        int locs;
        int domains;

        if( !ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_CATEGORY, i, &id, &name) || !name )
            continue;
        /* Zero is the decoder's "unstated" on all three record types and
         * `content.ini` reserves it (`zero = reserved`): a trigger bound to it
         * would match every uncategorised record in the cache. */
        if( id <= 0 )
        {
            report_error("category `%s` is id %d — 0 is the decoder's \"unstated\" "
                         "and must never be a name",
                         name, id);
            continue;
        }
        objs = ToriRSServer_ObjCategoryMembers(id);
        npcs = ToriRSServer_NpcCategoryMembers(id);
        locs = ToriRSServer_LocCategoryMembers(id);
        if( objs == 0 && npcs == 0 && locs == 0 )
        {
            report_error("category %d (%s) is carried by no obj, npc or loc record — "
                         "a trigger bound to it can never fire, and nothing else "
                         "in this tree can tell you that",
                         id, name);
            continue;
        }
        domains = (objs > 0) + (npcs > 0) + (locs > 0);
        if( domains > 1 )
            shared++;
        else if( objs )
            obj_named++;
        else if( npcs )
            npc_named++;
        else
            loc_named++;
        if( g_verbose )
            report_info("%-22s id %-5d %d obj(s), %d npc(s), %d loc(s)", name, id, objs,
                        npcs, locs);
    }
    fprintf(stderr,
            "        %d category name(s): %d obj-only, %d npc-only, %d loc-only, %d shared\n",
            total, obj_named, npc_named, loc_named, shared);
}

/*
 * Loc ids the door validator rejected, so --prune-doors can rewrite the config
 * without them. Collected rather than acted on immediately because a pair is
 * two lines in the file and both halves have to go.
 */
static int g_rejected[2048];
static int g_rejected_count;

static void
reject_door(int loc_id)
{
    if( g_rejected_count < (int)(sizeof(g_rejected) / sizeof(g_rejected[0])) )
        g_rejected[g_rejected_count++] = loc_id;
}

static int
door_rejected(int loc_id)
{
    for( int i = 0; i < g_rejected_count; i++ )
    {
        if( g_rejected[i] == loc_id )
            return 1;
    }
    return 0;
}

/* Is the record `[symbol]` one validate_doors rejected (either half of its
 * pair)? */
static int
door_section_rejected(const char* header)
{
    char symbol[256];
    char* end;
    int loc_id;
    const struct ToriRSServerLocDef* def;

    snprintf(symbol, sizeof(symbol), "%s", header + 1);
    end = strchr(symbol, ']');
    if( end )
        *end = '\0';
    loc_id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_LOC, symbol);
    def = loc_id >= 0 ? ToriRSServer_ContentLoc(loc_id) : NULL;
    return def && (door_rejected(def->loc_id) || door_rejected(def->next_loc_stage));
}

/* Copy `path` without its rejected records' sections (a section runs from its
 * `[name]` to the next blank line). Returns how many it dropped; a file with
 * none is left untouched. -1 when it cannot be rewritten. */
static int
prune_doors_file(const char* path)
{
    char temp[1200];
    char raw[1024];
    FILE* in;
    FILE* out;
    int dropped = 0;
    int skipping = 0;

    in = fopen(path, "rb");
    if( !in )
    {
        fprintf(stderr, "ToriRSServer_Pack: the loc list names %s, which does not open\n", path);
        return -1;
    }
    while( fgets(raw, sizeof(raw), in) )
    {
        if( raw[0] == '[' && door_section_rejected(raw) )
            dropped++;
    }
    if( dropped == 0 )
    {
        fclose(in);
        return 0;
    }
    rewind(in);
    snprintf(temp, sizeof(temp), "%s.new", path);
    out = fopen(temp, "wb");
    if( !out )
    {
        fclose(in);
        fprintf(stderr, "ToriRSServer_Pack: cannot write %s\n", temp);
        return -1;
    }
    while( fgets(raw, sizeof(raw), in) )
    {
        if( raw[0] == '[' )
            skipping = door_section_rejected(raw);
        else if( raw[0] == '\n' || raw[0] == '\r' )
        {
            if( skipping )
            {
                skipping = 0;
                continue;
            }
        }
        if( !skipping )
            fputs(raw, out);
    }
    fclose(in);
    fclose(out);
    if( rename(temp, path) != 0 )
    {
        fprintf(stderr, "ToriRSServer_Pack: cannot replace %s\n", path);
        return -1;
    }
    return dropped;
}

/*
 * Rewrite the loc files that state the door pairs the cache rejected.
 *
 * This is the step that turns the door pairings' guesswork into data. They were
 * derived from naming conventions — the only way past OpenRune's 13 curated ones —
 * and about one in seven of those turns out to be
 * scenery that merely reads like a door (`wooden_fur_door_always_closed`,
 * `lassar_door_closed_noop`, a dozen Colosseum gates). Deriving broadly and
 * then deleting whatever the cache disagrees with is more honest than either
 * trusting the names or hand-curating four hundred pairs.
 *
 * Which file a record is in is the tree revision's loc list's to say
 * (pack/<rev>/loc.packsources: each record stated once, wherever its file
 * is): every file it names is read for its `[name]` headers, and a file
 * stating a rejected record is rewritten without it. No file is found by its
 * name or its folder.
 *
 * Both halves of a rejected pair are removed: half a door is worse than none.
 */
static int
prune_doors(const char* content)
{
    static const char* const tails[] = { ".loc" };
    struct RSCache_PackSources listed;
    char list[1100];
    char why[1600];
    int dropped = 0;
    int files = 0;
    int ok = 1;

    if( !RSCache_TreePackDir(content, list, sizeof(list) - 32) )
    {
        fprintf(stderr, "ToriRSServer_Pack: %s/meta.ini names no revision, so no loc list\n", content);
        return 0;
    }
    strcat(list, "/loc.packsources");
    if( !RSCache_PackSourcesRead(list, tails, 1, &listed, why, sizeof(why)) )
    {
        fprintf(stderr, "ToriRSServer_Pack: %s\n", why);
        return 0;
    }
    for( int i = 0; i < listed.count; i++ )
    {
        char path[1200];
        int n;

        snprintf(path, sizeof(path), "%s/%s", content, listed.paths[i]);
        n = prune_doors_file(path);
        if( n < 0 )
            ok = 0;
        else if( n > 0 )
        {
            dropped += n;
            files++;
            fprintf(stderr, "        pruned %d loc section(s) from %s\n", n, listed.paths[i]);
        }
    }
    RSCache_PackSourcesFree(&listed);
    fprintf(stderr, "        pruned %d loc section(s) from %d file(s) of %s\n", dropped, files, list);
    return ok;
}

/*
 * The `names/pins.ini` symbol closure used to live here, and it is gone.
 *
 * It existed to make absorbing a *new cache* reviewable: pin every symbol the
 * server names to the id it resolved to, so `cachepack unpack --compare` could
 * report the six changes that land on something content refers to rather than
 * the 1,877 that do not. Real value, for a problem this tree no longer has —
 * the client cache is pinned to one revision (docs/archive/2026-07/CONTENT_PACK_PLAN.md §0,
 * decision 1), and a future release is absorbed by exporting it into a second
 * content tree and running `diff -r`, which is ordinary reviewable text and a
 * better artifact than a fingerprint file.
 *
 * Listed here rather than merely deleted so nobody re-adds it by reflex: what
 * would justify it is the cache stopping being frozen, and nothing else.
 */

/*
 * Server-only ids have to clear the cache's own high-water mark.
 *
 * An unpinned name in `pack/<rev>/<ns>.pack` (a record no client cache holds) takes
 * an id past the namespace's pinned high-water mark (rscache_nameids.h,
 * RSCache_ServerOnlyIdBase). The loader computes that mark from the tables:
 * `pack/osrs243/<ns>.pack` and every pinned line of ours. That is only right
 * while the member index covers every id the cache uses, so this holds it
 * against the cache in front of it: a server-only id at or below the group's
 * last file id would be an id the client already gives to another record.
 *
 * The varp group is not the varp namespace's ceiling: a varbit can be based on
 * a varp the group has no record for (cache.osrs239's group ended at 5704 and
 * its varbits reached 5724, and twenty server varps once landed on packed
 * combat varbits that way), so for varps the highest basevar counts too.
 *
 * (This replaced the check of content.ini's per-namespace floors, which are
 * gone with tools/ss_allocate.py.)
 */
/* The config group each namespace's records live in. Asset tables are left out
 * — they are addressed by reference table rather than by config group, and
 * cachepack is what walks those.
 *
 * File scope: the server-only id check below walks it. */
static const struct
{
    enum ToriRSServerPackKind kind;
    int config_kind;
} k_config_groups[] = {
    { TORIRSSERVER_PACK_NPC,      RSCACHE_DAT2_CONFIG_KIND_NPC       },
    { TORIRSSERVER_PACK_OBJ,      RSCACHE_DAT2_CONFIG_KIND_OBJECT    },
    { TORIRSSERVER_PACK_LOC,      RSCACHE_DAT2_CONFIG_KIND_LOCS      },
    { TORIRSSERVER_PACK_SEQ,      RSCACHE_DAT2_CONFIG_KIND_SEQUENCE  },
    { TORIRSSERVER_PACK_SPOTANIM, RSCACHE_DAT2_CONFIG_KIND_SPOTANIM  },
    { TORIRSSERVER_PACK_INV,      RSCACHE_DAT2_CONFIG_KIND_INV       },
    { TORIRSSERVER_PACK_VARP,     RSCACHE_DAT2_CONFIG_KIND_VARPLAYER },
    { TORIRSSERVER_PACK_VARBIT,   RSCACHE_DAT2_CONFIG_KIND_VARBIT    },
    { TORIRSSERVER_PACK_PARAM,    RSCACHE_DAT2_CONFIG_KIND_PARAMS    },
    { TORIRSSERVER_PACK_STRUCT,   RSCACHE_DAT2_CONFIG_KIND_STRUCT    },
    { TORIRSSERVER_PACK_ENUM,     RSCACHE_DAT2_CONFIG_KIND_ENUM      },
    { TORIRSSERVER_PACK_HITSPLAT, RSCACHE_DAT2_CONFIG_KIND_HITSPLAT  },
    { TORIRSSERVER_PACK_DBTABLE,  RSCACHE_DAT2_CONFIG_KIND_DBTABLE   },
};

static void
validate_server_only_ids(
    struct RSCache_Dat2Disk* disk,
    const char* content_dir)
{
    int table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_CONFIGS);
    int checked = 0;
    int server_only = 0;
    int problems = 0;

    for( size_t g = 0; g < sizeof(k_config_groups) / sizeof(k_config_groups[0]); g++ )
    {
        const char* ns = ToriRSServer_ContentPackName(k_config_groups[g].kind);
        struct RSCache_NameIds ids;
        struct RSCache_Dat2DiskArchive* archive;
        char err[1600];
        int cache_max = -1;
        int lowest = -1;
        int unpinned = 0;

        if( !RSCache_NameIdsLoad(content_dir, ns, &ids, err, (int)sizeof(err)) )
        {
            report_error("%s", err);
            problems++;
            continue;
        }
        for( int r = 0; r < ids.count; r++ )
        {
            if( ids.rows[r].pinned )
                continue;
            unpinned++;
            if( lowest < 0 || (int)ids.rows[r].id < lowest )
                lowest = (int)ids.rows[r].id;
        }
        RSCache_NameIdsFree(&ids);
        if( unpinned == 0 )
            continue;

        archive = RSCache_Dat2DiskArchiveNewLoad(disk, table, k_config_groups[g].config_kind);
        if( !archive || !RSCache_Dat2DiskArchiveInitMetadata(disk, archive) )
        {
            report_warning("no %s config archive -- its %d server-only id(s) are unchecked", ns,
                           unpinned);
            if( archive )
                RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        for( int i = 0; i < archive->file_count; i++ )
        {
            int id = archive->file_ids ? archive->file_ids[i] : i;
            if( id > cache_max )
                cache_max = id;
        }
        RSCache_Dat2DiskArchiveFree(archive);
        if( k_config_groups[g].kind == TORIRSSERVER_PACK_VARP )
        {
            int basevar_max = ToriRSServer_VarbitMaxBasevar();

            if( basevar_max < 0 )
                report_warning("varp: no varbit table loaded -- server-only varps are checked "
                               "against the varp group alone, which does not see varbits "
                               "based past the group's end");
            else if( basevar_max > cache_max )
                cache_max = basevar_max;
        }
        checked++;
        server_only += unpinned;
        if( lowest <= cache_max )
        {
            report_error("%s: server-only ids start at %d, but the cache uses ids up to %d -- "
                         "pack/<rev>/%s.pack is missing the cache's top records, so the "
                         "pinned high-water mark is too low",
                         ns, lowest, cache_max, ns);
            problems++;
        }
        else if( g_verbose )
            report_info("%-10s %d server-only id(s) from %d, cache max %d", ns, unpinned, lowest,
                        cache_max);
    }
    fprintf(stderr, "server-only ids\n        %d namespace(s), %d id(s) checked against the "
                    "cache%s\n",
            checked, server_only, problems ? ", WITH COLLISIONS" : "");
}

static void
validate_doors(
    struct RSCache_Dat2Disk* disk,
    struct RSCache* profile)
{
    int table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_CONFIGS);
    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(disk, table, RSCACHE_DAT2_CONFIG_KIND_LOCS);
    struct RSCache_FileList* files;
    struct RSCache_Dat2ConfigLoc** configs;
    int highest = -1;
    int pairs = 0;
    int dropped = 0;
    /*
     * The two ids this validator is *about*, resolved through the pack.
     *
     * They were `TORIRSSERVER_LOC_CATEGORY_DOOR_CLOSED` / `_OPENED`, a private enum
     * whose two values happened to be 1 and 2, until the loc category became a
     * real namespace. Naming them here is what `k_expect` above already does with
     * obj symbols and is what a validator is for — it is checking a claim the
     * content tree makes, so it has to be able to say which claim. Nothing in
     * `src/torirsserver/` outside this file and that table may spell one.
     */
    int door_closed = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_CATEGORY, "door_closed");
    int door_opened = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_CATEGORY, "door_opened");
    int door_selfstage = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_CATEGORY, "door_selfstage");
    /* A long fence gate's leaves self-stage on the same facts; only the swing
     * geometry differs (`general_use/osrs243/gates.rs2`). */
    int gate_selfstage = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_CATEGORY, "gate_selfstage");
    int selfstage = 0;
    int selfstage_bad = 0;

    if( door_closed <= 0 || door_opened <= 0 )
    {
        report_error("pack/<rev>/category.pack names no door_closed/door_opened — every pair in "
                     "the door table would go unchecked, which is worse than a bad pair");
        if( archive )
            RSCache_Dat2DiskArchiveFree(archive);
        return;
    }

    if( !archive || !RSCache_Dat2DiskArchiveInitMetadata(disk, archive) )
    {
        report_error("no loc config archive in the cache");
        return;
    }
    files = RSCache_FileListNewFromDecode(archive->data, archive->data_size,
                                          archive->file_count);
    if( !files )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return;
    }
    for( int i = 0; i < archive->file_count; i++ )
    {
        if( archive->file_ids[i] > highest )
            highest = archive->file_ids[i];
    }
    configs = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)(highest + 1), sizeof(*configs));
    for( int i = 0; i < archive->file_count; i++ )
    {
        int id = archive->file_ids[i];

        if( id < 0 || files->file_sizes[i] <= 0 )
            continue;
        configs[id] = RSCache_Dat2ConfigLocNewDecodeProfile(profile, files->files[i],
                                                            files->file_sizes[i]);
    }

    /*
     * Every door pair, checked against the cache.
     *
     * Most of them are *derived* — proposed from OpenRune's gameval names by
     * a naming convention, which cannot tell a real pair from a
     * coincidence. This is the check that makes that guesswork safe: a closed
     * door has an Open action and its partner does not, and a pair that fails
     * either half is reported so it can be dropped from the config rather than
     * left to produce a door that opens into nothing.
     */
    fprintf(stderr, "door pairings\n");
    for( int loc_id = 0; loc_id <= highest; loc_id++ )
    {
        const struct ToriRSServerLocDef* def = ToriRSServer_ContentLoc(loc_id);

        if( !def )
            continue;
        /*
         * A self-staging door is checked on different facts, because it is a
         * different claim: not "these two records are two halves of one door"
         * but "this ONE record can be both halves". It has no partner to name
         * (`doors/osrs243/doors_selfstage.rs2` re-adds the same loc id with its
         * op renamed, using LOC_ADD_CHANGE_V2's per-placement menu), so the
         * pairing test above has nothing to test — and running it anyway would
         * report all two hundred of them as opening into nothing.
         *
         * What IS worth checking is the one fact the swing depends on: the
         * cache gives it an Open op. `doors_selfstage.loc` is generated from
         * `tools/door_audit.py`, which reads the same cache and applies the same
         * rule, so this is the second reader agreeing — the point of a
         * validator, and the thing that goes red if the generator is ever run
         * against a different revision than the server boots.
         */
        if( (door_selfstage > 0 && def->category == door_selfstage) ||
            (gate_selfstage > 0 && def->category == gate_selfstage) )
        {
            selfstage++;
            if( !configs[loc_id] )
            {
                report_warning("loc %d (%s) is marked door_selfstage but is not in the cache",
                               loc_id, def->symbol ? def->symbol : "?");
                selfstage_bad++;
            }
            else if( !loc_has_open_op(configs[loc_id], "Open") )
            {
                report_warning("loc %d (%s) is marked door_selfstage but has no Open action, "
                               "so nothing can start the swing",
                               loc_id, def->symbol ? def->symbol : "?");
                selfstage_bad++;
            }
            else if( def->next_loc_stage >= 0 )
            {
                /* Both mechanisms on one record. `doors.rs2` would swap it for
                 * its partner and `doors_selfstage.rs2` would swing it in
                 * place; which one runs is decided by the category, so the
                 * param is either dead or the category is wrong, and neither is
                 * visible from the game. */
                report_warning("loc %d (%s) is door_selfstage and also names next_loc_stage "
                               "%d — it cannot be both paired and self-staging",
                               loc_id, def->symbol ? def->symbol : "?", def->next_loc_stage);
                selfstage_bad++;
            }
            continue;
        }
        if( def->category != door_closed && def->category != door_opened )
            continue;
        pairs++;

        if( !configs[loc_id] )
        {
            report_warning("loc %d (%s) is not in the cache", loc_id,
                           def->symbol ? def->symbol : "?");
            reject_door(loc_id);
            dropped++;
            continue;
        }
        if( def->next_loc_stage < 0 || def->next_loc_stage > highest ||
            !configs[def->next_loc_stage] )
        {
            report_warning("loc %d (%s) opens into %d, which is not in the cache", loc_id,
                           def->symbol ? def->symbol : "?", def->next_loc_stage);
            reject_door(loc_id);
            dropped++;
            continue;
        }
        /* The test that separates a door from a wall that looks like one. A
         * closed door offers "Open"; scenery with a door-shaped name does not,
         * and would otherwise sit in the table waiting to swallow a click. */
        if( def->category == door_closed && !loc_has_open_op(configs[loc_id], "Open") )
        {
            report_warning("loc %d (%s) is marked door_closed but has no Open action",
                           loc_id, def->symbol ? def->symbol : "?");
            reject_door(loc_id);
            dropped++;
        }
    }
    fprintf(stderr, "        %d door locs, %d questionable\n", pairs, dropped);
    fprintf(stderr, "        %d self-staging door locs, %d questionable\n", selfstage,
            selfstage_bad);

    for( int i = 0; i <= highest; i++ )
    {
        if( configs[i] )
            RSCache_Dat2ConfigLocFree(configs[i]);
    }
    ToriMem_Free(ToriMem_ServerContent(), configs);
    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
}

/* ------------------------------------------------------------------ */
/* Entry point                                                         */
/* ------------------------------------------------------------------ */

static void
usage(void)
{
    fprintf(stderr,
            "usage: ToriRSServer_Pack [--check-only] [--content DIR] [--cache DIR] [-v]\n"
            "\n"
            "  --check-only     validate and exit non-zero on any error. This is\n"
            "                   all the tool does, so the flag is accepted for the\n"
            "                   documented invocation rather than changing anything\n"
            "  --content DIR    content tree (default OSRS-Content/osrs-content)\n"
            "  --cache DIR      source cache (default cache.osrs239)\n"
            "  --prune-doors    rewrite the loc files (of the loc list) stating\n"
            "                   the door pairs the cache rejects, without them\n"
            "  -v               list every definition as it is checked\n");
}

int
main(
    int argc,
    char** argv)
{
    const char* content = "OSRS-Content/osrs-content";
    /* Pack validates against the pristine unpack source, not the baked client
     * cache the live server shares with the client. */
    const char* cache = TORIRSSERVER_CACHE_DIR_DEFAULT;
    int prune = 0;

    for( int i = 1; i < argc; i++ )
    {
        if( strcmp(argv[i], "--content") == 0 && i + 1 < argc )
            content = argv[++i];
        else if( strcmp(argv[i], "--cache") == 0 && i + 1 < argc )
            cache = argv[++i];
        else if( strcmp(argv[i], "--check-only") == 0 )
            ; /* validation is all there is; accepted so the documented
               * `ToriRSServer_Pack --check-only` invocation says what it means */
        else if( strcmp(argv[i], "--prune-doors") == 0 )
            prune = 1;
        else if( strcmp(argv[i], "-v") == 0 )
            g_verbose = 1;
        else
        {
            usage();
            return 2;
        }
    }

    /*
     * Every config record from the server pack, by the server's own load
     * (ToriRSServer_BootLoadContent): a validator reading a different source from
     * the server would be checking something the server never loads. No pack, or
     * a stale one, is a validator failure naming the command that builds it.
     */
    {
        /* The revision `cache` is, as the server boots it
         * (TORIRSSERVER_CACHE_REVISION): the record codecs follow it. */
        struct ToriRSServerBootConfig defaults;

        ToriRSServer_BootDefaults(&defaults);
        ToriRSServer_SetCacheRevision(defaults.cache_revision);
    }
    if( ToriRSServer_BootLoadContent(content, cache) != 0 )
        return 1;

    g_errors += ToriRSServer_ContentErrorCount();

    validate_spawns();
    validate_requirements();
    validate_categories(content);
    {
        struct RSCache profile = ToriRSServer_CacheProfile();
        struct RSCache_Dat2Disk* disk;

        disk = RSCache_Dat2DiskNewFromDirectory(cache);
        if( disk )
        {
            RSCache_Dat2DiskSetProfile(disk, &profile);
            validate_server_only_ids(disk, content);
            validate_doors(disk, &profile);
            RSCache_Dat2DiskFree(disk);
            if( prune )
                prune_doors(content);
        }
        else
        {
            report_error("cannot open the cache at %s", cache);
        }
    }

    fprintf(stderr, "ToriRSServer_Pack: %d error(s), %d warning(s)\n", g_errors, g_warnings);
    return g_errors ? 1 : 0;
}
