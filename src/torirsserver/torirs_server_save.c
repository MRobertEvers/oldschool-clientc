/*
 * Player persistence. See torirs_server_save.h.
 */

#include "torirs_server_save.h"
#include "mem/torirs_mem.h"
#include <assert.h>

#include "torirs_server.h"
#include "torirs_server_container.h"
#include "torirs_server_content.h"
#include "torirs_server_friends.h"
#include "torirs_server_friendchat.h"

#include "3rd/ini/ini.h"
#include "content/content_register.h"
#include "rscache_nameids.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/*
 * Bumped when a field changes meaning rather than when one is added.
 *
 * Adding a key needs no bump: an unknown key is skipped on load and a missing
 * one keeps its default, so old and new saves both work. A bump is for the case
 * where the same key now means something different, which is the only situation
 * a reader cannot detect on its own.
 */
#define TORIRSSERVER_SAVE_VERSION 1

/* ------------------------------------------------------------------ */
/* Names                                                               */
/* ------------------------------------------------------------------ */

const char*
ToriRSServer_SaveName(
    enum ToriRSServerPackKind kind,
    int id,
    char* buf,
    size_t buf_size)
{
    const char* name;

    assert(buf);
    assert(buf_size >= 16);
    if( id < 0 )
        return "null";
    name = ToriRSServer_ContentSymbolName(kind, id);
    if( name && name[0] )
        return name;
    /* A number of ours is not a name: the next build may give it to another
     * record, and a player's items hang on it. The packs are refused when their
     * ids are not this server's (ToriRSServer_PackIdsCheck), so none gets here.
     * A release build that has one all the same writes it, loudly: the loader
     * never reads such a number as a record (save_id_direct), it keeps the
     * lines, and nothing is lost. */
    if( id >= (int)RSCache_ServerOnlyIdBase(ToriRSServer_ContentPackName(kind)) )
    {
        fprintf(stderr,
                "torirsserver: SAVE: %s %d is one of ours and has no name in this server's tables: "
                "written as a number, and kept unread until it is named by hand\n",
                ToriRSServer_ContentPackName(kind), id);
        assert(!"a save would name a record of ours by its number");
    }
    snprintf(buf, buf_size, "%d", id);
    return buf;
}

/* A key or section header the reader can hold: `prefix` bytes, then `name`.
 * 3rd/ini stops at the first line over its bound and drops every line after
 * it, so a save that wrote one would lose its [random], its varps, its bank
 * at the next login. Checked at the write, where the name is. */
#define SAVE_KEY_MAX sizeof(((struct INIElement*)0)->_keyval.name)
#define SAVE_SECTION_MAX sizeof(((struct INIElement*)0)->_section.name)

static void
save_assert_fits(
    const char* name,
    size_t prefix,
    size_t bound)
{
    assert(name);
    assert(prefix + strlen(name) < bound);
}

/* What the loads since the last ToriRSServer_SaveLoadStatsReset met that a
 * loaded player does not show (torirs_server_save.h). */
static struct ToriRSServerSaveLoadStats g_load_stats;

void
ToriRSServer_SaveLoadStatsReset(void)
{
    memset(&g_load_stats, 0, sizeof(g_load_stats));
}

struct ToriRSServerSaveLoadStats
ToriRSServer_SaveLoadStatsGet(void)
{
    return g_load_stats;
}

/* A token that is all digits: a save written before names. */
static int
save_token_is_number(const char* token)
{
    if( !token[0] )
        return 0;
    for( const char* c = token; *c; c++ )
    {
        if( !isdigit((unsigned char)*c) )
            return 0;
    }
    return 1;
}

/* The id `token` names as it is written, with no rename applied: the name
 * exactly as `kind`'s table spells it, and nothing else. A var's
 * `varp_` / `varbit_` kind (and our `torirs_`) is part of its name; a save that spells
 * it with the prefix dropped (or added) names a record the content does not
 * have, which the rename table may name and the load otherwise keeps
 * (docs/PACK_REVCONFIG.md, "Names, not ids, on disk"). */
static int
save_id_direct(
    enum ToriRSServerPackKind kind,
    const char* token)
{
    int id;

    if( strcmp(token, "null") == 0 )
        return TORIRSSERVER_SAVE_ID_NULL;
    if( save_token_is_number(token) )
    {
        /* An id the tables this server booted with do not have is a record
         * the content lacks, the same as a name it lacks: held, not loaded
         * as an item or a room nothing can describe. */
        const char* name;

        id = atoi(token);
        /* A number of ours says nothing about which record it was: ids of ours
         * are the build's (ToriRSServer_SaveName never writes one). */
        if( id >= (int)RSCache_ServerOnlyIdBase(ToriRSServer_ContentPackName(kind)) )
            return TORIRSSERVER_SAVE_ID_UNKNOWN;
        name = ToriRSServer_ContentSymbolName(kind, id);
        if( !name || !name[0] )
            return TORIRSSERVER_SAVE_ID_UNKNOWN;
        g_load_stats.numeric++;
        return id;
    }
    id = ToriRSServer_ContentSymbol(kind, token);
    if( id >= 0 )
        return id;
    return TORIRSSERVER_SAVE_ID_UNKNOWN;
}

/* The longest chain of renames followed for one token: a record renamed in
 * each of this many cache upgrades in a row. */
#define SAVE_RENAME_HOPS 8

int
ToriRSServer_SaveId(
    enum ToriRSServerPackKind kind,
    const char* token)
{
    int id;

    assert(token);
    id = save_id_direct(kind, token);
    /* A number that names nothing now may be one of OURS from before names:
     * the old-id record (port/save_old_ids.compack) says which name it was,
     * and that name (or what it was renamed to) is the record. Jagex's
     * numbers are still the cache's and never in that record. */
    if( id == TORIRSSERVER_SAVE_ID_UNKNOWN && save_token_is_number(token) )
    {
        const char* old_name = ToriRSServer_ContentSaveOldIdName(kind, atoi(token));

        if( old_name )
        {
            token = old_name;
            id = save_id_direct(kind, token);
            if( id != TORIRSSERVER_SAVE_ID_UNKNOWN )
            {
                g_load_stats.numeric++;
                g_load_stats.old_ids++;
            }
        }
        else if( !ToriRSServer_ContentSaveOldIdsPath()[0] )
        {
            /* Absent, not empty: say why such a number stays unnamed, once
             * per boot (a save of ours holds many). */
            static int s_said;

            if( !s_said )
            {
                s_said = 1;
                fprintf(stderr,
                    "torirsserver: a save holds %s, a number that names nothing, and port/save_old_ids.compack "
                    "is absent: numeric keys of ours cannot be named\n",
                    token);
            }
        }
    }
    /* A name the content no longer has may be one it renamed
     * (port/renames.compack, written by the cache upgrade). */
    for( int hop = 0; id == TORIRSSERVER_SAVE_ID_UNKNOWN && hop < SAVE_RENAME_HOPS; hop++ )
    {
        const char* renamed = ToriRSServer_ContentRenamed(kind, token);

        if( !renamed )
            break;
        token = renamed;
        id = save_id_direct(kind, token);
        if( id != TORIRSSERVER_SAVE_ID_UNKNOWN )
            g_load_stats.renames++;
    }
    return id;
}

/* ------------------------------------------------------------------ */
/* Kept lines                                                          */
/* ------------------------------------------------------------------ */

static char*
save_kept_copy(const char* text)
{
    size_t size = strlen(text) + 1;
    char* copy = (char*)ToriMem_Alloc(ToriMem_ServerPlayers(), size);

    assert(copy);
    memcpy(copy, text, size);
    return copy;
}

void
ToriRSServer_SaveKeptFree(struct ToriRSServerSaveKept* kept)
{
    if( !kept )
        return;
    for( int i = 0; i < kept->count; i++ )
    {
        ToriMem_Free(ToriMem_ServerPlayers(), kept->lines[i].section);
        ToriMem_Free(ToriMem_ServerPlayers(), kept->lines[i].key);
        ToriMem_Free(ToriMem_ServerPlayers(), kept->lines[i].value);
    }
    ToriMem_Free(ToriMem_ServerPlayers(), kept->lines);
    kept->lines = NULL;
    kept->count = 0;
    kept->capacity = 0;
}

/*
 * Why a line is held. Each has its own sentence in the load's report
 * (save_report_print): a line is held for more reasons than a name the
 * content lacks, and "is not in this content" was false for every other one.
 */
enum SaveKeptWhy
{
    /** The line names a record this content does not have. */
    SAVE_KEPT_UNKNOWN = 0,
    /** A held item: every slot it could come back to is taken. */
    SAVE_KEPT_NO_SLOT,
    /** An item whose slot is past the end of its inventory. */
    SAVE_KEPT_PAST_END,
    /** A bank line, and this player has no bank. */
    SAVE_KEPT_NO_BANK,
    /** A `container.<inv>` line, and the inv is not a container here. */
    SAVE_KEPT_NO_CONTAINER,
    /** A held item: the stack it would join cannot take its count. */
    SAVE_KEPT_OVERFLOW,
    /** An item var: the item it belongs to is not in its slot. */
    SAVE_KEPT_VAR_NO_ITEM,
    /** An item var: the item already has TORIRSSERVER_ITEM_VAR_MAX others. */
    SAVE_KEPT_VAR_FULL,
    /** A house line: the house names a dbrow this content does not have. */
    SAVE_KEPT_HOUSE_UNKNOWN,
    /** A held house: the player has a house now, and it is not merged. */
    SAVE_KEPT_HOUSE_BUILT,
    /** A held house: another held house came back instead. */
    SAVE_KEPT_HOUSE_QUEUED,
    /** A held house: every dbrow resolves, and the house is not valid. */
    SAVE_KEPT_HOUSE_INVALID,
    /** A `[kept.<section>]` this server does not read. */
    SAVE_KEPT_SECTION,
    /** A varp this content does not save (no `scope=perm`), in a save that
     *  is not a checkpoint: an older writer or older content kept it. */
    SAVE_KEPT_NOT_PERM,
    SAVE_KEPT_WHY_COUNT
};

/* Why a held line is let go: not lost, already stated by the save. */
enum SaveDropWhy
{
    /** The save also states a value for the same record outside [kept.*],
     *  written later than the held one. */
    SAVE_DROP_NEWER = 0,
    /** A held bank placeholder, and the bank holds the item or its
     *  placeholder already. */
    SAVE_DROP_PLACEHOLDER,
    SAVE_DROP_WHY_COUNT
};

/* The first line of one reason, as the report quotes it. Heap copies, so
 * nothing is cut short. */
struct SaveReportFirst
{
    int count;
    /* The kind of record `token` names ("obj", "varp", ...); static. */
    const char* what;
    char* token;
    /* The section as the file spells it: `kept.inv` for a held line. */
    char* section;
};

/* What one load held back and let go, for the one line it says about it. */
struct SaveKeptReport
{
    int count;
    int dropped;
    struct SaveReportFirst held[SAVE_KEPT_WHY_COUNT];
    struct SaveReportFirst drop[SAVE_DROP_WHY_COUNT];
};

static void
save_report_note(
    struct SaveReportFirst* first,
    const char* what,
    const char* token,
    const char* section,
    int from_kept)
{
    char spelled[SAVE_SECTION_MAX + 8];

    assert(what);
    assert(token);
    assert(section);
    if( first->count++ > 0 )
        return;
    snprintf(spelled, sizeof(spelled), "%s%s", from_kept ? "kept." : "", section);
    first->what = what;
    first->token = save_kept_copy(token);
    first->section = save_kept_copy(spelled);
}

static void
save_report_free(struct SaveKeptReport* report)
{
    for( int i = 0; i < SAVE_KEPT_WHY_COUNT; i++ )
    {
        ToriMem_Free(ToriMem_ServerPlayers(), report->held[i].token);
        ToriMem_Free(ToriMem_ServerPlayers(), report->held[i].section);
    }
    for( int i = 0; i < SAVE_DROP_WHY_COUNT; i++ )
    {
        ToriMem_Free(ToriMem_ServerPlayers(), report->drop[i].token);
        ToriMem_Free(ToriMem_ServerPlayers(), report->drop[i].section);
    }
    memset(report, 0, sizeof(*report));
}

/*
 * Hold a line the load could not place. `what` and `token` name the record
 * the reason turns on, for the report; `from_kept` says the line came from a
 * [kept.*] section (the report quotes the section as the file spells it).
 *
 * The one line that is not held is one whose section name leaves no room for
 * the `kept.` in front of it: it could be written but never read back
 * (3rd/ini stops at a header over its bound, and takes the rest of the file
 * with it). No name this server writes is that long.
 */
static void
save_lines_push(
    struct ToriRSServerSaveKept* list,
    const char* section,
    const char* key,
    const char* value)
{
    struct ToriRSServerSaveKeptLine* line;

    assert(section);
    assert(key);
    assert(value);
    if( list->count == list->capacity )
    {
        int capacity = list->capacity ? list->capacity * 2 : 8;

        list->lines = (struct ToriRSServerSaveKeptLine*)ToriMem_Realloc(
            ToriMem_ServerPlayers(), list->lines, (size_t)capacity * sizeof(*list->lines));
        assert(list->lines);
        list->capacity = capacity;
    }
    line = &list->lines[list->count++];
    line->section = save_kept_copy(section);
    line->key = save_kept_copy(key);
    line->value = save_kept_copy(value);
}

static void
save_keep(
    struct ToriRSServerPlayer* player,
    struct SaveKeptReport* report,
    const char* section,
    const char* key,
    const char* value,
    int from_kept,
    enum SaveKeptWhy why,
    const char* what,
    const char* token)
{
    assert(section);
    assert(why >= 0);
    assert(why < SAVE_KEPT_WHY_COUNT);
    if( strlen(section) + sizeof("kept.") > SAVE_SECTION_MAX )
    {
        fprintf(stderr,
                "torirsserver: save %s: [%s] is too long a section to keep a line of; "
                "'%s = %s' is dropped\n",
                player->account_name[0] ? player->account_name : "?", section, key, value);
        return;
    }
    save_lines_push(&player->save_kept, section, key, value);
    report->count++;
    save_report_note(&report->held[why], what, token, section, from_kept);
}

/* A section whose items a `<section>_var` / `container_var.<inv>` keys by
 * slot: `inv` for `inv_var`. 0 when `var_section` is not one. */
static int
save_item_section(
    const char* var_section,
    char* out,
    size_t out_size)
{
    size_t length = strlen(var_section);

    if( strncmp(var_section, "container_var.", 14) == 0 )
    {
        snprintf(out, out_size, "container.%s", var_section + 14);
        return 1;
    }
    if( length > 4 && strcmp(var_section + length - 4, "_var") == 0 )
    {
        snprintf(out, out_size, "%.*s", (int)(length - 4), var_section);
        return 1;
    }
    return 0;
}

/* A held item that came back into a slot other than the one its line
 * names, so its held vars can follow it. */
struct SaveMoved
{
    char* section;
    int from_slot;
    int to_slot;
    int obj_id;
};

/* One load: the player, the section being read, and what it held back. */
struct SaveLoad
{
    struct ToriRSServerPlayer* player;
    struct SaveKeptReport report;
    /* The section being read, without the `kept.` of a held one. */
    char section[SAVE_SECTION_MAX];
    /* 1 while a held line is placed (save_load_held): it was held by an
     * earlier load and goes around what the regular sections loaded, not
     * over it. */
    int kept;
    /* The house's lines, [poh_rooms] and [poh_decorations]. Applied once the
     * file is read: a house loads whole or not at all (save_load_house). */
    struct ToriRSServerSaveKept house;
    struct ToriRSServerSaveKept house_kept;
    /* Every [kept.<section>] line, section without `kept.`, placed once the
     * whole file is read: a hand edit or an offline tool can put a regular
     * section after a held one, and the held line must not take a slot the
     * regular one then writes over. */
    struct ToriRSServerSaveKept held;
    struct SaveMoved* moved;
    int moved_count;
    int moved_capacity;
    /* The varps a regular [varps] line set: a held line for one of them is
     * older than the value the save states, and is let go. */
    uint8_t varp_loaded[(TORIRSSERVER_VARP_SLOTS + 7) / 8]; /* by varp slot */
    /* The file is a checkpoint (it carries [clock]): every varp is its. */
    int checkpoint;
};

/*
 * Whether a save keeps varp `varp`: the content's `scope=perm`, or every
 * varp in a checkpoint. The writer writes exactly these and the loader sets
 * exactly these, so a save loads as the player it was written from. Until
 * 2026-12-11 the loader set any varp a line named, and a save from an older
 * writer (or older content) that held a temp varp loaded it once and lost
 * it at the next logout: --migrate-saves saw testc.ini load 6 Jagex varps
 * (varp_5825 = 5370 ...) and its rewrite load them as 0.
 */
static int
save_varp_kept(
    int varp,
    int checkpoint)
{
    const struct ToriRSServerVarpDef* def = ToriRSServer_ContentVarp(varp);

    return checkpoint || (def && def->scope_perm);
}

/* Whether the file carries a `[clock]` section: a checkpoint's. */
static int
save_text_is_checkpoint(
    const uint8_t* data,
    long size)
{
    static const char k_clock[] = "[clock]";
    long const n = (long)sizeof(k_clock) - 1;

    for( long at = 0; at + n <= size; at++ )
    {
        if( (at == 0 || data[at - 1] == '\n') && memcmp(data + at, k_clock, (size_t)n) == 0 )
            return 1;
    }
    return 0;
}

static void
save_load_keep(
    struct SaveLoad* load,
    const char* key,
    const char* value,
    enum SaveKeptWhy why,
    const char* what,
    const char* token)
{
    save_keep(load->player, &load->report, load->section, key, value, load->kept, why, what,
              token);
}

static void
save_load_drop(
    struct SaveLoad* load,
    enum SaveDropWhy why,
    const char* what,
    const char* token)
{
    assert(why >= 0);
    assert(why < SAVE_DROP_WHY_COUNT);
    load->report.dropped++;
    save_report_note(&load->report.drop[why], what, token, load->section, load->kept);
}

static void
save_load_moved(
    struct SaveLoad* load,
    int from_slot,
    int to_slot,
    int obj_id)
{
    struct SaveMoved* moved;

    if( load->moved_count == load->moved_capacity )
    {
        int capacity = load->moved_capacity ? load->moved_capacity * 2 : 8;

        load->moved = (struct SaveMoved*)ToriMem_Realloc(
            ToriMem_ServerPlayers(), load->moved, (size_t)capacity * sizeof(*load->moved));
        assert(load->moved);
        load->moved_capacity = capacity;
    }
    moved = &load->moved[load->moved_count++];
    moved->section = save_kept_copy(load->section);
    moved->from_slot = from_slot;
    moved->to_slot = to_slot;
    moved->obj_id = obj_id;
}

/* Where the held item of `item_section`'s `slot` came back to this load, if
 * it is `obj_id` (any obj when -1); -1 when it did not. */
static int
save_load_moved_to(
    const struct SaveLoad* load,
    const char* item_section,
    int slot,
    int obj_id)
{
    for( int i = 0; i < load->moved_count; i++ )
    {
        const struct SaveMoved* moved = &load->moved[i];

        if( moved->from_slot == slot && strcmp(moved->section, item_section) == 0 &&
            (obj_id < 0 || moved->obj_id == obj_id) )
            return moved->to_slot;
    }
    return -1;
}

/* The obj a line this load held names for `item_section`'s `slot`, into
 * `out`; 0 when it held none. */
static int
save_load_held_item(
    const struct SaveLoad* load,
    const char* item_section,
    int slot,
    char* out,
    size_t out_size)
{
    const struct ToriRSServerSaveKept* kept = &load->player->save_kept;

    for( int i = 0; i < kept->count; i++ )
    {
        const struct ToriRSServerSaveKeptLine* line = &kept->lines[i];
        char obj[128];

        if( strcmp(line->section, item_section) != 0 || atoi(line->key) != slot )
            continue;
        if( sscanf(line->value, "%127s", obj) != 1 )
            continue;
        snprintf(out, out_size, "%s", obj);
        return 1;
    }
    return 0;
}

static void
save_load_free(struct SaveLoad* load)
{
    ToriRSServer_SaveKeptFree(&load->house);
    ToriRSServer_SaveKeptFree(&load->house_kept);
    ToriRSServer_SaveKeptFree(&load->held);
    for( int i = 0; i < load->moved_count; i++ )
        ToriMem_Free(ToriMem_ServerPlayers(), load->moved[i].section);
    ToriMem_Free(ToriMem_ServerPlayers(), load->moved);
    load->moved = NULL;
    load->moved_count = 0;
    load->moved_capacity = 0;
    save_report_free(&load->report);
}

/* ------------------------------------------------------------------ */
/* Write                                                               */
/* ------------------------------------------------------------------ */

/*
 * A save's text, composed in memory.
 *
 * The writer used to fprintf straight into the file, which made every logout
 * a disk write inside the tick. Composing first splits the two halves: the
 * text needs the player and is built on the tick, the write needs only the
 * text and goes to the blocking-call pool when a sink is installed
 * (ToriRSServer_SaveSetSink).
 */
struct SaveText
{
    char* data;
    size_t len;
    size_t cap;
};

static void
save_printf(
    struct SaveText* out,
    const char* fmt,
    ...)
{
    va_list args;
    int need;

    assert(out);
    assert(fmt);
    va_start(args, fmt);
    need = vsnprintf(NULL, 0, fmt, args);
    va_end(args);
    assert(need >= 0);
    if( out->len + (size_t)need + 1 > out->cap )
    {
        size_t cap = out->cap ? out->cap : 4096;

        while( cap < out->len + (size_t)need + 1 )
            cap *= 2;
        out->data = ToriMem_Realloc(ToriMem_ServerPlayers(), out->data, cap);
        assert(out->data);
        out->cap = cap;
    }
    va_start(args, fmt);
    vsnprintf(out->data + out->len, out->cap - out->len, fmt, args);
    va_end(args);
    out->len += (size_t)need;
}

static ToriRSServerSaveSink g_save_sink;
static void* g_save_sink_ctx;

void
ToriRSServer_SaveSetSink(
    ToriRSServerSaveSink sink,
    void* ctx)
{
    g_save_sink = sink;
    g_save_sink_ctx = ctx;
}

/* Hand the composed text to the sink, or write it here when there is none
 * (the embedded world, scriptrun, the selftests) and for a checkpoint, whose
 * caller reads the result back at once. Takes the text either way. */
static int
save_commit(
    const struct ToriRSServerPlayer* player,
    const char* path,
    struct SaveText* text,
    int checkpoint)
{
    int ok;

    if( !text->data )
        save_printf(text, "%s", "");
    if( g_save_sink && !checkpoint )
    {
        g_save_sink(g_save_sink_ctx, player->account_name, path, text->data, text->len);
        return 1;
    }
    ok = ToriRSServer_SaveWriteText(path, text->data);
    ToriMem_Free(ToriMem_ServerPlayers(), text->data);
    return ok;
}

/* A bank placeholder: an obj the cache states a placeholder template for
 * (obj opcode 149), the only obj a slot holds at a count of 0. */
static int
save_is_placeholder(int obj_id)
{
    return obj_id >= 0 && ToriRSServer_ObjInfo(obj_id)->placeholder_template >= 0;
}

static void
write_items(
    struct SaveText* file,
    const char* section,
    const struct ToriRSServerItem* slots,
    int slot_count)
{
    char name[32];

    save_printf(file, "\n[%s]\n; <slot> = <obj> <count>\n", section);
    for( int slot = 0; slot < slot_count; slot++ )
    {
        if( slots[slot].obj_id < 0 )
            continue;
        /* A bank placeholder is an obj at a count of 0 (torirs_server_bank.c
         * bank_slot_emptied) and is saved as one; any other count of 0 is an
         * empty slot. Dropping placeholders here left a hole in the tab at the
         * next login. */
        if( slots[slot].count <= 0 && !save_is_placeholder(slots[slot].obj_id) )
            continue;
        save_printf(file, "%d = %s %d\n", slot,
                    ToriRSServer_SaveName(TORIRSSERVER_PACK_OBJ, slots[slot].obj_id, name,
                                          sizeof(name)),
                    slots[slot].count);
    }
}

static void
write_item_vars(
    struct SaveText* file,
    const char* section,
    const struct ToriRSServerItem* slots,
    int slot_count)
{
    int any = 0;
    char name[32];

    for( int slot = 0; slot < slot_count; slot++ )
    {
        if( slots[slot].obj_id < 0 )
            continue;
        for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
        {
            if( slots[slot].var_key[v] < 0 )
                continue;
            if( !any )
            {
                save_printf(file, "\n[%s]\n; <slot> <key_obj> = <value>\n", section);
                any = 1;
            }
            const char* key_name = ToriRSServer_SaveName(
                TORIRSSERVER_PACK_OBJ, slots[slot].var_key[v], name, sizeof(name));

            save_assert_fits(key_name, 8, SAVE_KEY_MAX); /* "<slot> " */
            save_printf(file, "%d %s = %d\n", slot, key_name, slots[slot].var_val[v]);
        }
    }
}

static void
write_poh(
    struct SaveText* file,
    const struct ToriRSServerPohState* poh)
{
    save_printf(file,
            "\n[poh]\n"
            "schema_version = %d\n"
            "owns_house = %d\n"
            "location = %d\n"
            "style = %d\n"
            "locked = %d\n"
            "door_mode = %d\n"
            "teleport_inside = %d\n"
            "default_build_mode = %d\n"
            "grid_size = %d\n"
            "servant_type = %d\n"
            "servant_paid = %d\n"
            "servant_last_task = %d\n"
            "money_bag = %d\n"
            "family_crest = %d\n"
            "head_trophies = %d\n"
            "fish_trophies = %d\n"
            "spice_red = %d\n"
            "spice_orange = %d\n"
            "spice_brown = %d\n"
            "spice_yellow = %d\n"
            "tip_coins = %d\n"
            "tip_platinum = %d\n"
            "tip_notify = %d\n"
            "tip_auto_bank = %d\n"
            "treasure_coins = %d\n"
            "treasure_ready_minute = %d\n"
            "boss_jars = %d\n"
            "dummy_variants = %d\n"
            "games_prize_coins = %d\n"
            "style_unlocks = %d\n",
            poh->schema_version, poh->owns_house, poh->location, poh->style,
            poh->locked, poh->door_mode, poh->teleport_inside,
            poh->default_build_mode, poh->grid_size, poh->servant_type,
            poh->servant_paid, poh->servant_last_task, poh->money_bag,
            poh->family_crest, poh->head_trophies, poh->fish_trophies,
            poh->spice_red, poh->spice_orange, poh->spice_brown,
            poh->spice_yellow, poh->tip_coins, poh->tip_platinum,
            poh->tip_notify, poh->tip_auto_bank, poh->treasure_coins,
            poh->treasure_ready_minute, poh->boss_jars, poh->dummy_variants,
            poh->games_prize_coins, poh->style_unlocks);

    char name[32];

    save_printf(file,
            "\n[poh_rooms]\n"
            "; <slot> = <room_dbrow> <x> <z> <level> <rotation> <door_mask>\n");
    for( int i = 0; i < poh->room_count; i++ )
    {
        const struct ToriRSServerPohRoom* room = &poh->rooms[i];

        save_printf(file, "%d = %s %d %d %d %d %d\n", i,
                ToriRSServer_SaveName(TORIRSSERVER_PACK_DBROW, room->dbrow, name, sizeof(name)),
                room->x, room->z, room->level, room->rotation, room->door_mask);
    }

    save_printf(file,
            "\n[poh_decorations]\n"
            "; <slot> = <room> <hotspot> <furniture_dbrow> <rotation> <flags>\n");
    for( int i = 0; i < poh->decoration_count; i++ )
    {
        const struct ToriRSServerPohDecoration* decoration = &poh->decorations[i];

        save_printf(file, "%d = %d %d %s %d %d\n", i, decoration->room,
                decoration->hotspot,
                ToriRSServer_SaveName(TORIRSSERVER_PACK_DBROW, decoration->furniture_dbrow, name,
                                      sizeof(name)),
                decoration->rotation, decoration->flags);
    }
}

/*
 * The lines the load could not place, each under `[kept.<section>]`
 * (torirs_server_save_kept.h). Written after every regular section, so the
 * load that reads them back already holds what those sections placed.
 *
 * The sections go out in the order of their names, not the order the load
 * held them in: a load re-holds its held items before its held vars
 * (save_load_held), so first-held order would move `[kept.inv_var]` behind
 * `[kept.bank]` on the next write, and a save nobody changed would change.
 */
static void
write_kept(
    struct SaveText* file,
    const struct ToriRSServerSaveKept* kept)
{
    const char* last = NULL;

    for( ;; )
    {
        const char* section = NULL;
        int i = 0;

        /* The least section name after the last one written. */
        for( int j = 0; j < kept->count; j++ )
        {
            const char* name = kept->lines[j].section;

            if( last && strcmp(name, last) <= 0 )
                continue;
            if( !section || strcmp(name, section) < 0 )
            {
                section = name;
                i = j;
            }
        }
        if( !section )
            break;
        last = section;
        save_assert_fits(section, sizeof("kept.") - 1, SAVE_SECTION_MAX);
        save_printf(file,
                    "\n[kept.%s]\n; held: this content could not place these lines. Loaded "
                    "again when it can.\n",
                    section);
        for( int j = i; j < kept->count; j++ )
        {
            if( strcmp(kept->lines[j].section, section) != 0 )
                continue;
            save_assert_fits(kept->lines[j].key, 0, SAVE_KEY_MAX);
            save_assert_fits(kept->lines[j].value, 0,
                             sizeof(((struct INIElement*)0)->_keyval.value));
            save_printf(file, "%s = %s\n", kept->lines[j].key, kept->lines[j].value);
        }
    }
}

/*
 * The one serialiser behind both entry points below.
 *
 * `checkpoint` is the quest harness's leg checkpoint (`::checkpoint <k>`,
 * docs/quest_authoring/relay.md "Checkpoints"): the same file a logout writes,
 * plus the two things a logout deliberately leaves behind because they belong
 * to one session and not to the character -- every non-zero varp whatever its
 * `scope` (a quest's temp progress flags live in `scope=temp` varps, and a leg
 * resumed without them is a different leg), and `map_clock`. Both write the
 * player's own random stream (seam28's per-entity streams): a checkpoint so a
 * fight resumed from it rolls as it would have in the full run, a logout so
 * the next session continues the stream rather than replaying it.
 */
static int
save_player_write(
    const struct ToriRSServerPlayer* player,
    const char* path,
    int checkpoint)
{
    struct SaveText text = { 0 };
    struct SaveText* file = &text;
    struct ToriRSServerSailingSave sailing;
    ToriRSServer_VesselCapturePlayer(player, &sailing);
    int save_x = player->x, save_z = player->z, save_level = player->level;
    if( player->world && ToriRSServer_VesselAtTile(player->world, player->x, player->z) )
    {
        save_x = sailing.shore_x;
        save_z = sailing.shore_z;
        save_level = sailing.shore_level;
        if( save_x <= 0 || save_x >= 6400 || save_z <= 0 || save_z >= 16384 ||
            save_level != 0 )
        { save_x = 3059; save_z = 2979; save_level = 0; }
    }

    assert(path);
    if( !*path )
        return 0;

    /* The text is composed here, on the tick, because it reads the player;
     * writing it is IO and goes wherever the sink says (save_commit). */

    save_printf(file,
            "; ToriRSServer player save. Written by torirs_server_save.c; safe to hand-edit.\n"
            "; A key this server does not know is skipped, and a missing one keeps\n"
            "; whatever a fresh character would have — so an old save still loads.\n"
            "\n[player]\n"
            "version = %d\n"
            "name = %s\n"
            "display_name = %s\n"
            "x = %d\n"
            "z = %d\n"
            "level = %d\n"
            "run_energy = %d\n"
            "run_toggle = %d\n"
            "client_layout_mode = %d\n",
            TORIRSSERVER_SAVE_VERSION, player->account_name, player->display_name, save_x,
            save_z, save_level,
            player->run_energy, player->run_toggle, player->client_layout_mode);
    /* Tolerance survives a logout (wiki Tolerance: "logging out is not classed
     * as leaving the area"), so the regions and the count are part of the
     * character: x z level of each region, then the ticks. */
    if( player->tolerance_set )
        save_printf(file, "tolerance = %d %d %d %d %d %d %d\n",
                player->tolerance_x[0], player->tolerance_z[0], player->tolerance_level[0],
                player->tolerance_x[1], player->tolerance_z[1], player->tolerance_level[1],
                player->tolerance_ticks);

    /*
     * The three chat filter modes.
     *
     * Read out of the friend service, not off `player`: the service holds the
     * live copy, keyed by name37, because `isVisibleTo` has to answer for names
     * whose player slot is gone (torirs_server_friends.h). This is the one
     * place that copy has to be turned back into a durable byte, and logout
     * calls SavePlayer before ToriRSServer_FriendsLogout, so the entry is still
     * registered here.
     *
     * A player the roster has never heard of -- an unnamed selftest fixture, a
     * save taken before login registered the name -- writes no section at all,
     * rather than writing ToriRSServer_FriendsChatModes' unknown-name answer.
     * That answer is private OFF, deliberately, because an unknown name must
     * not be assumed visible; persisting it would silently switch Private Chat
     * off for a character who never touched the filter.
     */
    if( player->name37 != 0 && ToriRSServer_FriendsWorld(player->name37) != 0 )
    {
        int public_mode = 0;
        int private_mode = TORIRSSERVER_CHAT_PRIVATE_ON;
        int trade_mode = 0;

        ToriRSServer_FriendsChatModes(player->name37, &public_mode, &private_mode,
                                      &trade_mode);
        save_printf(file, "\n[chat]\n; public 0-3, private 0-2, trade 0-2; 0 is ON in each\n"
                      "public = %d\nprivate = %d\ntrade = %d\n",
                public_mode, private_mode, trade_mode);
    }

    /*
     * Friends chat: the channel this player owns (its prefix as base 37, who
     * may enter, talk and kick) and the channel they were talking in, so the
     * next login can rejoin it (`~friendchat_login`, clientscript
     * chatchannel_login). Logout calls this before
     * ToriRSServer_FriendchatLogout, so the player is still a member here.
     */
    {
        int enabled = 0, enter = 0, talk = 0, kick = 0;
        int64_t prefix37 = 0;
        char channel[16];

        if( player->name37 != 0 &&
            ToriRSServer_FriendchatSaveFields(player, &enabled, &prefix37, &enter, &talk, &kick,
                                              channel, (int)sizeof(channel)) )
            save_printf(file,
                        "\n[friendchat]\n; ranks: -1 anyone, 0 friends, 1..6 recruit..general, "
                        "7 only the owner\nenabled = %d\nprefix37 = %lld\nenter = %d\n"
                        "talk = %d\nkick = %d\nchannel = %s\n",
                        enabled, (long long)prefix37, enter, talk, kick, channel);
    }

    save_printf(file, "\n[sailing]\nshore = %d %d %d\naboard = %d %d %d\n",
            sailing.shore_x, sailing.shore_z, sailing.shore_level,
            sailing.aboard_slot, sailing.deck_x, sailing.deck_z);
    for( int slot = 0; slot < 5; ++slot )
    {
        const struct ToriRSServerSavedBoat* boat = &sailing.boats[slot];
        if( boat->config_id < 1 || boat->config_id > 3 ) continue;
        save_printf(file, "boat%d = %d %d %d %d %d %d %d %d %d\n", slot + 1,
                boat->config_id, boat->fine_x, boat->fine_z, boat->angle, boat->hp,
                boat->name_descriptor, boat->name_noun, boat->anchored, boat->motes);
        for( int h = 0; h < 13; ++h )
            if( boat->resources[h][0] || boat->resources[h][1] )
                save_printf(file, "resource%d_%d = %d %d\n", slot + 1, h,
                        boat->resources[h][0], boat->resources[h][1]);
    }

    /*
     * The character's own face.
     *
     * Written as one line each because the two halves have different shapes:
     * `gender` is a flag, the kits are sparse (only the seven body positions
     * are ever set, and -1 means "follow player/osrs243/appearance.enum"), and
     * the five colours are a fixed row. A save with none of this reads back as
     * a character who has never been through the design panel, which is
     * exactly what an old save is.
     */
    save_printf(file, "\n[appearance]\n; gender, then <wearpos> = <idk> and colours\n");
    save_printf(file, "gender = %d\n", player->gender);
    for( int i = 0; i < TORIRSSERVER_APPEARANCE_SLOTS; i++ )
        if( player->appearance_kit[i] >= 0 )
            save_printf(file, "kit%d = %d\n", i, player->appearance_kit[i]);
    save_printf(file, "colours =");
    for( int i = 0; i < TORIRSSERVER_APPEARANCE_COLOURS; i++ )
        save_printf(file, " %d", player->body_colour[i]);
    save_printf(file, "\n");

    save_printf(file, "\n[stats]\n; <stat> = <boosted> <xp_tenths>\n");
    for( int stat = 0; stat < TORIRSSERVER_STAT_COUNT; stat++ )
    {
        /* Skip the untouched majority: 23 stats of `1 0` is noise in a file
         * whose whole point is being readable. Base level is derived from XP
         * on load, so it is not written. */
        if( player->stat_xp_tenths[stat] == 0 && player->stat_boosted[stat] <= 1 )
            continue;
        save_printf(file, "%d = %d %d\n", stat, player->stat_boosted[stat],
                player->stat_xp_tenths[stat]);
    }

    write_items(file, "inv", player->inv, TORIRSSERVER_INV_SLOTS);
    write_item_vars(file, "inv_var", player->inv, TORIRSSERVER_INV_SLOTS);
    write_items(file, "worn", player->worn, TORIRSSERVER_WORN_SLOTS);
    write_item_vars(file, "worn_var", player->worn, TORIRSSERVER_WORN_SLOTS);
    if( player->bank.slots && player->bank.size > 0 )
    {
        write_items(file, "bank", player->bank.slots, player->bank.size);
        write_item_vars(file, "bank_var", player->bank.slots, player->bank.size);
    }

    /*
     * Everything else the registry holds, keyed by inv id.
     *
     * Three hardcoded `write_items` calls and a fixed `enum SaveSection` were
     * the third copy of `container_for`'s three cases — persistence could only
     * save the containers the resolver could name, which is how a container the
     * client can be shown became one that vanishes at logout.
     *
     * The three above keep their spelled sections: they are what a person
     * hand-editing a save is looking for, and an old file still loads. What
     * separates them from the rest is not their ids but that the registry does
     * not own their storage, so the test is `owns_items` — no inv id in the
     * loop.
     */
    for( int i = 0; i < TORIRSSERVER_CONTAINER_MAX; i++ )
    {
        const struct ToriRSServerContainer* row = &player->containers[i];
        char section[SAVE_SECTION_MAX];
        char inv_name[32];
        const char* inv;

        if( !row->used || !row->owns_items || !row->items || row->slots <= 0 )
            continue;
        inv = ToriRSServer_SaveName(TORIRSSERVER_PACK_INV, (int)row->inv_id, inv_name,
                                    sizeof(inv_name));
        save_assert_fits(inv, sizeof("container_var."), SAVE_SECTION_MAX);
        snprintf(section, sizeof(section), "container.%s", inv);
        write_items(file, section, row->items, row->slots);
        snprintf(section, sizeof(section), "container_var.%s", inv);
        write_item_vars(file, section, row->items, row->slots);
    }

    /*
     * Only `scope=perm` varps.
     *
     * Content's decision, not the engine's — the same rule LostCity uses, and
     * the reason `ToriRSServerVarpDef.scope_perm` has been read off `.varp` configs
     * and ignored since that reader was written. An *undeclared* varp is server
     * bookkeeping and is deliberately not saved, matching the transmit gate's
     * default: if content never said the variable exists, the engine has no
     * business making it outlive the session.
     */
    save_printf(file, "\n[varps]\n; only varps whose .varp config says scope=perm\n");
    for( int slot = 0; slot < TORIRSSERVER_VARP_SLOTS; slot++ )
    {
        int const varp = ToriRSServer_VarpAtSlot(slot);
        char name[32];

        if( varp < 0 )
            continue;
        /* At its default (`varp_defaults`, else 0) it needs no line: the load
         * puts the default back first. A 0 on a varp whose default is -1 is a
         * value, and is written. */
        if( ToriRSServer_Varp(player, varp) == ToriRSServer_WorldVarpDefault(varp) )
            continue;
        if( !save_varp_kept(varp, checkpoint) )
            continue;
        {
            const char* varp_name =
                ToriRSServer_SaveName(TORIRSSERVER_PACK_VARP, varp, name, sizeof(name));

            save_assert_fits(varp_name, 0, SAVE_KEY_MAX);
            save_printf(file, "%s = %d\n", varp_name, (int)ToriRSServer_Varp(player, varp));
        }
    }

    write_poh(file, &player->poh);

    /* Read back by the [random] case of ToriRSServer_LoadPlayer, by every
     * save and not only a checkpoint. A character whose save carries no
     * stream re-seeds from its NAME at login (ToriRSServer_WorldPlayerRandom),
     * so a logout save without it made every session of that character roll
     * the same sequence from the top. For `asdf` the sixth, ninth and tenth
     * draws of that sequence are 0.0008, 0.0038 and 0.0045: the first kill of
     * every session landed, and the next three swings were 0, 0 and a
     * near-certain miss, every login (2026-10-15). A fixture carries no
     * [random], so a test still starts from the name seed, as before. */
    save_printf(file,
            "\n[random]\n; the player's own streams, continued across sessions\n"
            "engine = %u\nscript = %llu\nseeded = %d\n",
            (unsigned)player->random.engine, (unsigned long long)player->random.script,
            (int)player->random.seeded);

    write_kept(file, &player->save_kept);

    if( checkpoint )
    {
        /* Read back by the [clock] case of ToriRSServer_LoadPlayer
         * (checkpoint_restore_clock). The varps above include every one the
         * content stamps from map_clock -- `%action_delay = map_clock`,
         * `%frozen = add(map_clock, n)`, ~50 player varps in this pack, all but
         * two scope=temp (LostCity saves none of them) -- and each is only
         * meaningful against the clock it was stamped on. */
        assert(player->world);
        save_printf(file, "\n[clock]\n; map_clock when this checkpoint was written\nmap_clock = %d\n",
                player->world->tick);
    }

    return save_commit(player, path, &text, checkpoint);
}

int
ToriRSServer_SavePlayer(
    const struct ToriRSServerPlayer* player,
    const char* path)
{
    return save_player_write(player, path, 0);
}

int
ToriRSServer_SavePlayerCheckpoint(
    const struct ToriRSServerPlayer* player,
    const char* path)
{
    assert(player);
    assert(path);
    return save_player_write(player, path, 1);
}

const char*
ToriRSServer_CheckpointPath(int leg)
{
    static char path[1024];

    assert(leg > 0);
    snprintf(path, sizeof(path), "%s/checkpoints/%d.ini", ToriRSServer_SaveDir(), leg);
    return path;
}

/* ------------------------------------------------------------------ */
/* Read                                                                */
/* ------------------------------------------------------------------ */

enum SaveSection
{
    SAVE_NONE = 0,
    SAVE_PLAYER,
    SAVE_SAILING,
    /** `[chat]` -- the three CHAT_SETMODE filter modes. */
    SAVE_CHAT,
    /** `[friendchat]` -- the owned channel's settings and the joined one. */
    SAVE_FRIENDCHAT,
    /** `[appearance]` — gender, the seven body kits, the five design colours. */
    SAVE_APPEARANCE,
    SAVE_STATS,
    SAVE_INV,
    SAVE_WORN,
    SAVE_BANK,
    SAVE_INV_VAR,
    SAVE_WORN_VAR,
    SAVE_BANK_VAR,
    SAVE_VARPS,
    SAVE_POH,
    SAVE_POH_ROOMS,
    SAVE_POH_DECORATIONS,
    /** A `[container.<inv>]` section; the id is in `section_inv`. */
    SAVE_CONTAINER,
    /** A `[container_var.<inv>]` section; same `section_inv` / `section_row`. */
    SAVE_CONTAINER_VAR,
    /** `[random]` -- the player's own streams; every save writes it. */
    SAVE_RANDOM,
    /** `[clock]` -- map_clock at the checkpoint; only a checkpoint writes it. */
    SAVE_CLOCK,
    /** `[kept.<section>]` -- lines an earlier load held (save_load_held). */
    SAVE_HELD,
};

/*
 * A login from a leg checkpoint (the file carries `[clock] map_clock = N`):
 * move the world's clock FORWARD to N.
 *
 * The checkpoint carries every varp, and a class of them holds absolute
 * map_clock stamps: `%action_delay = map_clock` (bullroarer.rs2, every skill
 * loop), `%frozen = add(map_clock, n)`, the agility shortcuts' `*_used`, the
 * boss cooldowns -- about fifty player varps in this pack (seam31 lists them in
 * docs/quest_authoring/relay.md "Checkpoints"). A resumed run boots a fresh
 * world whose clock starts again from 0, so each stamp would read as thousands
 * of ticks in the future: `if(add(%action_delay, 8) > map_clock)` answered
 * "You're a bit too busy" to every bullroarer swing of a --from-leg legends run
 * (seam31 checkpoint_clock_and_last_leg). Restoring the clock keeps the whole
 * class consistent at once, with no per-var list to fall out of date, and
 * leaves every script that reads map_clock itself (a parity, a window) seeing
 * what the full run saw.
 *
 * Forward only: the jump is time passing, which every world timer already
 * accepts (an npc respawn or a shop restock that falls due fires). A world
 * already past N -- it cannot happen on a fresh boot, where the full run's clock
 * at leg k includes the same boot plus the legs -- keeps its clock and says so,
 * because a clock run backwards would push world timers into the future. The
 * player's `last_input_tick` moves with the clock: it was stamped when the
 * slot opened, a moment ago, not N ticks ago (combat's AFK rule reads it).
 */
static void
checkpoint_restore_clock(
    struct ToriRSServerPlayer* player,
    int saved_clock,
    const char* path)
{
    struct ToriRSServer* srv = player->world;
    int delta;

    assert(srv);
    if( saved_clock == srv->tick )
        return;
    if( saved_clock < srv->tick )
    {
        fprintf(stderr,
                "torirsserver: checkpoint %s was written at map_clock %d and this world is "
                "already at %d; the clock is not run backwards, so its clock-relative varps "
                "read %d tick(s) older\n",
                path, saved_clock, srv->tick, srv->tick - saved_clock);
        return;
    }
    delta = saved_clock - srv->tick;
    srv->tick = saved_clock;
    if( player->last_input_tick != TORIRSSERVER_INPUT_TICK_NEVER )
        player->last_input_tick += delta;
    fprintf(stderr,
            "torirsserver: checkpoint login from %s: map_clock %d -> %d (restored, so its "
            "clock-relative varps keep their meaning)\n",
            path, saved_clock - delta, saved_clock);
}

/* 1 for a section whose lines name records by name, and so can be held. A
 * held house may be one of several: `poh_rooms.<n>` (save_house_index). */
static int
save_section_holds(const char* name)
{
    static const char* const k_sections[] = {
        "inv", "worn", "bank", "inv_var", "worn_var", "bank_var", "varps",
    };

    for( size_t i = 0; i < sizeof(k_sections) / sizeof(k_sections[0]); i++ )
        if( strcmp(name, k_sections[i]) == 0 )
            return 1;
    return strncmp(name, "container.", 10) == 0 || strncmp(name, "container_var.", 14) == 0;
}

/* The first empty slot, or -1. */
static int
save_free_slot(
    const struct ToriRSServerItem* slots,
    int slot_count)
{
    for( int slot = 0; slot < slot_count; slot++ )
        if( slots[slot].obj_id < 0 )
            return slot;
    return -1;
}

/* The first slot holding `obj_id`, or -1. */
static int
save_find_obj(
    const struct ToriRSServerItem* slots,
    int slot_count,
    int obj_id)
{
    for( int slot = 0; slot < slot_count; slot++ )
        if( slots[slot].obj_id == obj_id )
            return slot;
    return -1;
}

/*
 * Where a held item comes back, around what the regular sections loaded:
 *
 *   - a placeholder the bank already remembers (it holds the item, or its
 *     placeholder) is let go: the bank states it already;
 *   - an obj this inventory stacks joins the stack it has, if any;
 *   - in the bank, an item takes its own placeholder's slot;
 *   - otherwise the slot its line names if that is free, else the first free
 *     one; with none it stays held.
 *
 * `always_stack` is the bank's policy; `row` is a registry container's, NULL
 * for inv and worn.
 */
static void
load_item_held(
    struct SaveLoad* load,
    struct ToriRSServerItem* slots,
    int slot_count,
    const struct ToriRSServerContainer* row,
    int always_stack,
    int slot,
    int obj_id,
    int count,
    const char* key,
    const char* value,
    const char* obj)
{
    int to = -1;

    if( save_is_placeholder(obj_id) )
    {
        int item = ToriRSServer_ObjInfo(obj_id)->placeholder_id;

        if( save_find_obj(slots, slot_count, obj_id) >= 0 ||
            (item >= 0 && save_find_obj(slots, slot_count, item) >= 0) )
        {
            save_load_drop(load, SAVE_DROP_PLACEHOLDER, "obj", obj);
            return;
        }
    }
    else
    {
        int stacks = always_stack || ToriRSServer_ObjInfo(obj_id)->stackable ||
                     (row && ToriRSServer_ContainerStacksObj(row, obj_id));

        if( stacks && (to = save_find_obj(slots, slot_count, obj_id)) >= 0 )
        {
            if( (long long)slots[to].count + count > 2147483647LL )
            {
                save_load_keep(load, key, value, SAVE_KEPT_OVERFLOW, "obj", obj);
                return;
            }
            slots[to].count += count;
            save_load_moved(load, slot, to, obj_id);
            return;
        }
        if( always_stack )
            to = ToriRSServer_ContainerPlaceholderSlot(slots, slot_count, obj_id);
    }
    if( to < 0 && slot >= 0 && slot < slot_count && slots[slot].obj_id < 0 )
        to = slot;
    if( to < 0 )
        to = save_free_slot(slots, slot_count);
    if( to < 0 )
    {
        save_load_keep(load, key, value, SAVE_KEPT_NO_SLOT, "obj", obj);
        return;
    }
    /* A placeholder's slot, or an empty one: no vars of another item stay. */
    ToriRSServer_ItemClearVars(&slots[to]);
    slots[to].obj_id = obj_id;
    slots[to].count = count;
    save_load_moved(load, slot, to, obj_id);
}

static void
load_item(
    struct SaveLoad* load,
    struct ToriRSServerItem* slots,
    int slot_count,
    const struct ToriRSServerContainer* row,
    int always_stack,
    const char* key,
    const char* value)
{
    int slot = atoi(key);
    int obj_id = -1;
    int count = 0;
    char obj[128];

    if( sscanf(value, "%127s %d", obj, &count) != 2 )
    {
        g_load_stats.dropped++;
        return;
    }
    obj_id = ToriRSServer_SaveId(TORIRSSERVER_PACK_OBJ, obj);
    if( obj_id == TORIRSSERVER_SAVE_ID_UNKNOWN )
    {
        save_load_keep(load, key, value, SAVE_KEPT_UNKNOWN, "obj", obj);
        return;
    }
    if( obj_id < 0 )
        return;
    /* A placeholder is saved at its count of 0 (write_items). */
    if( count <= 0 && !save_is_placeholder(obj_id) )
        return;
    if( count < 0 )
        count = 0;
    if( load->kept )
    {
        load_item_held(load, slots, slot_count, row, always_stack, slot, obj_id, count, key, value,
                       obj);
        return;
    }
    /* A slot this inventory does not have (it was made smaller): held, and
     * the next load puts it in a free slot. */
    if( slot < 0 || slot >= slot_count )
    {
        save_load_keep(load, key, value, SAVE_KEPT_PAST_END, "slot", key);
        return;
    }
    slots[slot].obj_id = obj_id;
    slots[slot].count = count;
}

/* 1 when `item` has `key_obj` set, or a free entry for it. */
static int
save_item_var_room(
    const struct ToriRSServerItem* item,
    int key_obj)
{
    for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
        if( item->var_key[v] == key_obj || item->var_key[v] < 0 )
            return 1;
    return 0;
}

static int
save_item_var_set(
    const struct ToriRSServerItem* item,
    int key_obj)
{
    for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
        if( item->var_key[v] == key_obj )
            return 1;
    return 0;
}

/*
 * An item var: `<slot> <key_obj> = <value>`.
 *
 * A var belongs to the item in its slot, and a held var line says which one:
 * its value is `<value> <owner_obj>`. Without the owner a held var came back
 * onto whatever its slot held by then (another item, moved there since), or
 * onto nothing when its item had come back to another slot.
 */
static void
load_item_var(
    struct SaveLoad* load,
    struct ToriRSServerItem* slots,
    int slot_count,
    const char* key,
    const char* value)
{
    int slot = -1;
    int key_obj = -1;
    int val = 0;
    int target = -1;
    char obj[128];
    char owner[128];
    char item_section[SAVE_SECTION_MAX];
    char held_value[192];
    int has_owner;

    if( sscanf(key, "%d %127s", &slot, obj) != 2 )
    {
        g_load_stats.dropped++;
        return;
    }
    if( !save_item_section(load->section, item_section, sizeof(item_section)) )
        return;
    key_obj = ToriRSServer_SaveId(TORIRSSERVER_PACK_OBJ, obj);
    if( !load->kept )
    {
        int item_here = slot >= 0 && slot < slot_count && slots[slot].obj_id >= 0;

        val = atoi(value);
        /* The item the var belongs to: the one in its slot, or the one this
         * load held from that slot. Neither: a var of an empty slot, which no
         * save writes (write_item_vars skips them) and nothing can read. */
        if( item_here )
        {
            char number[32];

            snprintf(owner, sizeof(owner), "%s",
                     ToriRSServer_SaveName(TORIRSSERVER_PACK_OBJ, slots[slot].obj_id, number,
                                           sizeof(number)));
        }
        else if( !save_load_held_item(load, item_section, slot, owner, sizeof(owner)) )
            return;
        snprintf(held_value, sizeof(held_value), "%d %s", val, owner);
        if( key_obj == TORIRSSERVER_SAVE_ID_UNKNOWN )
        {
            save_load_keep(load, key, held_value, SAVE_KEPT_UNKNOWN, "obj", obj);
            return;
        }
        if( key_obj < 0 )
            return;
        if( !item_here )
        {
            save_load_keep(load, key, held_value, SAVE_KEPT_VAR_NO_ITEM, "obj", owner);
            return;
        }
        if( !save_item_var_room(&slots[slot], key_obj) )
        {
            save_load_keep(load, key, held_value, SAVE_KEPT_VAR_FULL, "obj", owner);
            return;
        }
        ToriRSServer_ItemSetVar(&slots[slot], key_obj, val);
        return;
    }

    /* A held var coming back. */
    if( key_obj == TORIRSSERVER_SAVE_ID_UNKNOWN )
    {
        save_load_keep(load, key, value, SAVE_KEPT_UNKNOWN, "obj", obj);
        return;
    }
    if( key_obj < 0 )
        return;
    has_owner = sscanf(value, "%d %127s", &val, owner) == 2;
    if( !has_owner )
    {
        /* A held var written without its owner: its slot's item, if any. */
        val = atoi(value);
        target = save_load_moved_to(load, item_section, slot, -1);
        if( target < 0 && slot >= 0 && slot < slot_count && slots[slot].obj_id >= 0 )
            target = slot;
    }
    else
    {
        int owner_id = ToriRSServer_SaveId(TORIRSSERVER_PACK_OBJ, owner);

        if( owner_id >= 0 )
        {
            target = save_load_moved_to(load, item_section, slot, owner_id);
            if( target < 0 && slot >= 0 && slot < slot_count && slots[slot].obj_id == owner_id )
                target = slot;
            /* Moved by the player since: the first of its kind without one. */
            for( int s = 0; target < 0 && s < slot_count; s++ )
                if( slots[s].obj_id == owner_id && !save_item_var_set(&slots[s], key_obj) )
                    target = s;
        }
    }
    if( target < 0 )
    {
        if( has_owner )
            save_load_keep(load, key, value, SAVE_KEPT_VAR_NO_ITEM, "obj", owner);
        else
            save_load_keep(load, key, value, SAVE_KEPT_VAR_NO_ITEM, "slot", key);
        return;
    }
    if( save_item_var_set(&slots[target], key_obj) )
    {
        save_load_drop(load, SAVE_DROP_NEWER, "obj", obj);
        return;
    }
    if( !save_item_var_room(&slots[target], key_obj) )
    {
        save_load_keep(load, key, value, SAVE_KEPT_VAR_FULL, "slot", key);
        return;
    }
    ToriRSServer_ItemSetVar(&slots[target], key_obj, val);
}

/* ------------------------------------------------------------------ */
/* The house                                                           */
/* ------------------------------------------------------------------ */

struct SaveHouseLine
{
    int room_line; /* a [poh_rooms] line, else a [poh_decorations] one */
    int slot;
    char row[128];
    int a, b, c, d, e;
};

/*
 * Which held house a section is: `poh_rooms` / `poh_decorations` are the
 * first, `poh_rooms.<n>` / `poh_decorations.<n>` the n+1th. Every held house
 * has its own number, because a flat list cannot say where one ends: a house
 * with no decorations followed by one with some read as one house.
 * -1 when `section` is not a house section.
 */
static int
save_house_index(
    const char* section,
    int* room_line)
{
    const char* rest;
    int index = 0;

    if( strncmp(section, "poh_rooms", 9) == 0 )
    {
        rest = section + 9;
        *room_line = 1;
    }
    else if( strncmp(section, "poh_decorations", 15) == 0 )
    {
        rest = section + 15;
        *room_line = 0;
    }
    else
        return -1;
    if( !*rest )
        return 0;
    if( *rest != '.' || !isdigit((unsigned char)rest[1]) )
        return -1;
    for( rest++; *rest; rest++ )
    {
        if( !isdigit((unsigned char)*rest) || index > 100000 )
            return -1;
        index = index * 10 + (*rest - '0');
    }
    return index;
}

/* 1 when `line` is a line of house `house` this server can read. */
static int
save_house_parse(
    const struct ToriRSServerSaveKeptLine* line,
    int house,
    struct SaveHouseLine* out)
{
    if( save_house_index(line->section, &out->room_line) != house )
        return 0;
    out->slot = atoi(line->key);
    if( out->room_line )
        /* <room_dbrow> <x> <z> <level> <rotation> <door_mask> */
        return sscanf(line->value, "%127s %d %d %d %d %d", out->row, &out->a, &out->b, &out->c,
                      &out->d, &out->e) == 6;
    /* <room> <hotspot> <furniture_dbrow> <rotation> <flags> */
    return sscanf(line->value, "%d %d %127s %d %d", &out->a, &out->b, out->row, &out->c,
                  &out->d) == 5;
}

/* 1 when this content has every dbrow house `house` names; else 0 and the
 * first one it lacks in `token`. */
static int
save_house_resolves(
    const struct ToriRSServerSaveKept* lines,
    int house,
    char* token,
    size_t token_size)
{
    for( int i = 0; i < lines->count; i++ )
    {
        struct SaveHouseLine parsed;

        if( !save_house_parse(&lines->lines[i], house, &parsed) )
            continue;
        if( ToriRSServer_SaveId(TORIRSSERVER_PACK_DBROW, parsed.row) ==
            TORIRSSERVER_SAVE_ID_UNKNOWN )
        {
            snprintf(token, token_size, "%s", parsed.row);
            return 0;
        }
    }
    return 1;
}

/* Build the rooms and decorations house `house` states, in order. */
static void
save_house_apply(
    struct ToriRSServerPohState* poh,
    const struct ToriRSServerSaveKept* lines,
    int house)
{
    for( int i = 0; i < lines->count; i++ )
    {
        struct SaveHouseLine parsed;
        int dbrow;

        if( !save_house_parse(&lines->lines[i], house, &parsed) )
            continue;
        dbrow = ToriRSServer_SaveId(TORIRSSERVER_PACK_DBROW, parsed.row);
        if( parsed.room_line )
        {
            if( parsed.slot != poh->room_count || dbrow < 0 )
                continue;
            ToriRSServer_PohRoomAdd(poh, dbrow, parsed.a, parsed.b, parsed.c, parsed.d, parsed.e);
        }
        else
        {
            if( parsed.slot != poh->decoration_count )
                continue;
            ToriRSServer_PohDecorationSet(poh, parsed.a, parsed.b, dbrow, parsed.c, parsed.d);
        }
    }
}

static void
save_house_clear_rooms(struct ToriRSServerPohState* poh)
{
    memset(poh->rooms, 0, sizeof(poh->rooms));
    memset(poh->decorations, 0, sizeof(poh->decorations));
    poh->room_count = 0;
    poh->decoration_count = 0;
}

/* Hold every line of house `house` of `lines` as held house number
 * `as_index`, for `why`. */
static void
save_house_hold(
    struct SaveLoad* load,
    const struct ToriRSServerSaveKept* lines,
    int house,
    int as_index,
    int from_kept,
    enum SaveKeptWhy why,
    const char* token)
{
    for( int i = 0; i < lines->count; i++ )
    {
        const struct ToriRSServerSaveKeptLine* line = &lines->lines[i];
        int room_line = 0;
        char section[SAVE_SECTION_MAX];
        const char* base;

        if( save_house_index(line->section, &room_line) != house )
            continue;
        base = room_line ? "poh_rooms" : "poh_decorations";
        if( as_index == 0 )
            snprintf(section, sizeof(section), "%s", base);
        else
            snprintf(section, sizeof(section), "%s.%d", base, as_index);
        save_lines_push(&load->player->save_kept, section, line->key, line->value);
        load->report.count++;
        /* The dbrow the house lacks; for the other reasons, the line's slot. */
        save_report_note(&load->report.held[why], token[0] ? "dbrow" : "slot",
                         token[0] ? token : line->key, line->section, from_kept);
    }
}

/*
 * The house, once the whole file is read.
 *
 * A decoration names its room by index and a room its place in the grid, so
 * a house with one room held back is a different house: the decorations
 * after it land in the wrong rooms. It loads whole or it is held whole.
 *
 *   - The regular sections' house loads when this content has every dbrow it
 *     names. Otherwise every one of its lines is held and the player has no
 *     rooms.
 *   - A held house comes back only into a house with no rooms and no
 *     decorations, and only whole and valid. If the player built another
 *     meanwhile it stays held: nothing is lost, and nothing is merged.
 *   - Several houses can end up held (one was held, the next was built and
 *     then held too). Each keeps its own number (save_house_index); the first
 *     that can come back does, and the rest stay held, renumbered from 0 in
 *     the order they were held, the regular house's last.
 */
static void
save_load_house(struct SaveLoad* load)
{
    struct ToriRSServerPohState* poh = &load->player->poh;
    char token[128];
    int regular_held = 0;
    char regular_token[128];
    int restored = -1;
    int next_index = 0;
    int max_house = -1;

    regular_token[0] = '\0';
    if( load->house.count > 0 )
    {
        if( save_house_resolves(&load->house, 0, regular_token, sizeof(regular_token)) )
            save_house_apply(poh, &load->house, 0);
        else
            regular_held = 1;
    }
    for( int i = 0; i < load->house_kept.count; i++ )
    {
        int room_line = 0;
        int house = save_house_index(load->house_kept.lines[i].section, &room_line);

        if( house > max_house )
            max_house = house;
    }
    for( int house = 0; house <= max_house; house++ )
    {
        enum SaveKeptWhy why;
        int any = 0;

        for( int i = 0; i < load->house_kept.count && !any; i++ )
        {
            int room_line = 0;

            any = save_house_index(load->house_kept.lines[i].section, &room_line) == house;
        }
        if( !any )
            continue;
        token[0] = '\0';
        if( restored >= 0 )
            why = SAVE_KEPT_HOUSE_QUEUED;
        else if( poh->room_count != 0 || poh->decoration_count != 0 )
            why = SAVE_KEPT_HOUSE_BUILT;
        else if( !save_house_resolves(&load->house_kept, house, token, sizeof(token)) )
            why = SAVE_KEPT_HOUSE_UNKNOWN;
        else
        {
            save_house_apply(poh, &load->house_kept, house);
            if( ToriRSServer_PohValidate(poh) )
            {
                restored = house;
                continue;
            }
            save_house_clear_rooms(poh);
            why = SAVE_KEPT_HOUSE_INVALID;
        }
        save_house_hold(load, &load->house_kept, house, next_index++, 1, why, token);
    }
    if( regular_held )
        save_house_hold(load, &load->house, 0, next_index++, 0, SAVE_KEPT_HOUSE_UNKNOWN,
                        regular_token);
}

/*
 * Every [kept.<section>] line, once the regular sections are all read:
 * items, then item vars (a var follows its item to wherever it came back),
 * then varps; house lines are gathered for save_load_house.
 */
static void
save_load_held(struct SaveLoad* load)
{
    struct ToriRSServerPlayer* player = load->player;

    load->kept = 1;
    for( int pass = 0; pass < 2; pass++ )
    {
        for( int i = 0; i < load->held.count; i++ )
        {
            const struct ToriRSServerSaveKeptLine* line = &load->held.lines[i];
            const char* section = line->section;
            char item_section[SAVE_SECTION_MAX];
            int is_var = save_item_section(section, item_section, sizeof(item_section)) &&
                         save_section_holds(section);
            int room_line = 0;

            if( is_var != pass )
                continue;
            snprintf(load->section, sizeof(load->section), "%s", section);
            if( save_house_index(section, &room_line) >= 0 )
            {
                save_lines_push(&load->house_kept, section, line->key, line->value);
                continue;
            }
            if( !save_section_holds(section) )
            {
                save_load_keep(load, line->key, line->value, SAVE_KEPT_SECTION, "section",
                               section);
                continue;
            }
            if( strcmp(section, "varps") == 0 )
            {
                int varp = ToriRSServer_SaveId(TORIRSSERVER_PACK_VARP, line->key);

                if( varp == TORIRSSERVER_SAVE_ID_UNKNOWN )
                    save_load_keep(load, line->key, line->value, SAVE_KEPT_UNKNOWN, "varp",
                                   line->key);
                else if( ToriRSServer_VarpSlot(varp) >= 0 && !save_varp_kept(varp, load->checkpoint) )
                {
                    char held_name[32];
                    const char* spelled =
                        ToriRSServer_SaveName(TORIRSSERVER_PACK_VARP, varp, held_name, sizeof(held_name));

                    save_load_keep(load, spelled, line->value, SAVE_KEPT_NOT_PERM, "varp", spelled);
                }
                else if( ToriRSServer_VarpSlot(varp) >= 0 )
                {
                    int const slot = ToriRSServer_VarpSlot(varp);

                    if( load->varp_loaded[slot / 8] & (1u << (slot % 8)) )
                        save_load_drop(load, SAVE_DROP_NEWER, "varp", line->key);
                    else
                    {
                        load->varp_loaded[slot / 8] |= (uint8_t)(1u << (slot % 8));
                        ToriRSServer_VarpPut(player, varp, (int32_t)atoi(line->value));
                    }
                }
                continue;
            }
            if( strcmp(section, "inv") == 0 )
                load_item(load, player->inv, TORIRSSERVER_INV_SLOTS, NULL, 0, line->key,
                          line->value);
            else if( strcmp(section, "worn") == 0 )
                load_item(load, player->worn, TORIRSSERVER_WORN_SLOTS, NULL, 0, line->key,
                          line->value);
            else if( strcmp(section, "inv_var") == 0 )
                load_item_var(load, player->inv, TORIRSSERVER_INV_SLOTS, line->key, line->value);
            else if( strcmp(section, "worn_var") == 0 )
                load_item_var(load, player->worn, TORIRSSERVER_WORN_SLOTS, line->key,
                              line->value);
            else if( strcmp(section, "bank") == 0 || strcmp(section, "bank_var") == 0 )
            {
                if( !player->bank.slots || player->bank.size <= 0 )
                    save_load_keep(load, line->key, line->value, SAVE_KEPT_NO_BANK, "section",
                                   section);
                else if( pass == 0 )
                    load_item(load, player->bank.slots, player->bank.size, NULL, 1, line->key,
                              line->value);
                else
                    load_item_var(load, player->bank.slots, player->bank.size, line->key,
                                  line->value);
            }
            else
            {
                /* container.<inv> / container_var.<inv> */
                const char* inv = section + (pass == 0 ? 10 : 14);
                int inv_id = ToriRSServer_SaveId(TORIRSSERVER_PACK_INV, inv);
                struct ToriRSServerContainer* row = NULL;

                if( inv_id == TORIRSSERVER_SAVE_ID_UNKNOWN )
                {
                    save_load_keep(load, line->key, line->value, SAVE_KEPT_UNKNOWN, "inv", inv);
                    continue;
                }
                if( inv_id < 0 )
                    continue;
                /* An inventory the content has since made the world's (a shop
                 * once declared a player's own) is not this player's to fill:
                 * the lines are held. */
                if( ToriRSServer_ContainerScope((int32_t)inv_id) != TORIRSSERVER_CONTAINER_WORLD )
                    row = ToriRSServer_ContainerResolve(player->world, player, (int32_t)inv_id);
                if( !row || !row->items )
                    save_load_keep(load, line->key, line->value, SAVE_KEPT_NO_CONTAINER, "inv",
                                   inv);
                else if( pass == 0 )
                    load_item(load, row->items, row->slots, row, 0, line->key, line->value);
                else
                    load_item_var(load, row->items, row->slots, line->key, line->value);
            }
        }
    }
    load->kept = 0;
}

/* Append one reason's clause to the report. */
static void
save_report_clause(
    struct SaveText* text,
    const struct SaveReportFirst* first,
    const char* because)
{
    if( first->count == 0 )
        return;
    save_printf(text, "%s%d because %s (the first: %s '%s' in [%s])", text->len ? "; " : "",
                first->count, because, first->what, first->token, first->section);
}

/*
 * The one line a load says about what it held and let go: how many, and for
 * each reason how many and the first, in a sentence true of that reason.
 */
static void
save_report_print(
    const struct ToriRSServerPlayer* player,
    const struct SaveKeptReport* report)
{
    static const char* const k_held[SAVE_KEPT_WHY_COUNT] = {
        [SAVE_KEPT_UNKNOWN] = "this content has no record of that name",
        [SAVE_KEPT_NO_SLOT] = "every slot they could come back to is taken",
        [SAVE_KEPT_PAST_END] = "their slot is past the end of the inventory",
        [SAVE_KEPT_NO_BANK] = "this player has no bank to put them in",
        [SAVE_KEPT_NO_CONTAINER] = "their inv is not a container this server can make",
        [SAVE_KEPT_OVERFLOW] = "the stack they would join cannot take their count",
        [SAVE_KEPT_VAR_NO_ITEM] = "the item they are a var of is not where they can reach it",
        [SAVE_KEPT_VAR_FULL] = "the item they are a var of has no room for another var",
        [SAVE_KEPT_HOUSE_UNKNOWN] =
            "they are a house that names a dbrow this content does not have, and a house "
            "loads whole",
        [SAVE_KEPT_HOUSE_BUILT] = "they are a held house, and the player has a house now",
        [SAVE_KEPT_HOUSE_QUEUED] = "they are a held house, and an earlier held one came back",
        [SAVE_KEPT_HOUSE_INVALID] = "they are a held house that is not a valid house",
        [SAVE_KEPT_SECTION] = "they are in a held section this server does not read",
        [SAVE_KEPT_NOT_PERM] = "this content does not save those varps (no scope=perm), so a login does not set them",
    };
    static const char* const k_drop[SAVE_DROP_WHY_COUNT] = {
        [SAVE_DROP_NEWER] = "the save states a newer value for the same record",
        [SAVE_DROP_PLACEHOLDER] = "the bank already holds the item or its placeholder",
    };
    struct SaveText held = { 0 };
    struct SaveText dropped = { 0 };
    const char* name = player->account_name[0] ? player->account_name : "?";

    for( int i = 0; i < SAVE_KEPT_WHY_COUNT; i++ )
        save_report_clause(&held, &report->held[i], k_held[i]);
    for( int i = 0; i < SAVE_DROP_WHY_COUNT; i++ )
        save_report_clause(&dropped, &report->drop[i], k_drop[i]);
    if( report->count > 0 )
        fprintf(stderr,
                "torirsserver: save %s: %d line%s held, not loaded; every save writes them back "
                "under [kept.*]: %s\n",
                name, report->count, report->count == 1 ? "" : "s", held.data);
    if( report->dropped > 0 )
        fprintf(stderr, "torirsserver: save %s: %d held line%s let go: %s\n", name,
                report->dropped, report->dropped == 1 ? "" : "s", dropped.data);
    ToriMem_Free(ToriMem_ServerPlayers(), held.data);
    ToriMem_Free(ToriMem_ServerPlayers(), dropped.data);
}

int
ToriRSServer_LoadPlayer(
    struct ToriRSServerPlayer* player,
    const char* path)
{
    FILE* file;
    long size;
    uint8_t* data;
    int ok;

    assert(path);
    if( !*path )
        return 0;
    file = fopen(path, "rb");
    if( !file )
        return 0; /* a new character, not an error */

    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if( size <= 0 )
    {
        fclose(file);
        return 0;
    }
    data = (uint8_t*)ToriMem_Alloc(ToriMem_ServerPlayers(), (size_t)size);
    assert(data);
    if( fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        ToriMem_Free(ToriMem_ServerPlayers(), data);
        fclose(file);
        fprintf(stderr, "torirsserver: could not read %s\n", path);
        return 0;
    }
    fclose(file);
    ok = ToriRSServer_LoadPlayerFrom(player, data, size, path);
    ToriMem_Free(ToriMem_ServerPlayers(), data);
    return ok;
}

int
ToriRSServer_LoadPlayerFrom(
    struct ToriRSServerPlayer* player,
    const uint8_t* data,
    long size,
    const char* path)
{
    struct INIReader reader;
    struct INIElement element;
    enum SaveSection section = SAVE_NONE;
    int section_inv = -1;
    /* The inv a [container.<inv>] names, when this content has no such inv:
     * every line of the section is held. NULL otherwise. */
    const char* section_inv_unknown = NULL;
    struct ToriRSServerContainer* section_row = NULL;
    struct SaveLoad load = { 0 };
    int version = 0;
    int poh_version = 0;
    int checkpoint_clock = -1;
    int read;


    assert(player);
    assert(data);
    assert(path);
    if( size <= 0 )
        return 0;
    load.checkpoint = save_text_is_checkpoint(data, size);

    /* Loading overlays a live player in selftests as well as a fresh login.
     * Clear the old house first so absent rows cannot survive from the previous
     * record. An absent save returned above and leaves the new-character
     * default alone. */
    ToriRSServer_PohInit(&player->poh);
    /* And the lines the previous record held back: this file states its own. */
    ToriRSServer_SaveKeptFree(&player->save_kept);
    load.player = player;
    memset(&player->sailing, 0, sizeof(player->sailing));
    /* A save with no [chat] section is one written before the key existed, and
     * it means the same thing a fresh character does: all three modes ON, which
     * is 0 in each of the three encodings. Cleared here rather than trusted to
     * be clear because a load also overlays a live player. */
    player->saved_chat_public_mode = 0;
    player->saved_chat_private_mode = TORIRSSERVER_CHAT_PRIVATE_ON;
    player->saved_chat_trade_mode = 0;
    player->friendchat_saved = 0;
    player->friendchat_saved_enabled = 0;
    player->friendchat_saved_prefix37 = 0;
    player->friendchat_saved_enter = TORIRSSERVER_FRIENDCHAT_RANK_ANYONE;
    player->friendchat_saved_talk = TORIRSSERVER_FRIENDCHAT_RANK_ANYONE;
    player->friendchat_saved_kick = TORIRSSERVER_FRIENDCHAT_RANK_OWNER;
    player->friendchat_saved_channel[0] = '\0';

    ini_reader_init(&reader);
    while( (read = ini_reader_next(&reader, (uint8_t*)data, (uint32_t)size, &element)) ==
           TORI_INI_ERR_OK )
    {
        const char* key;
        const char* value;

        if( element.kind == INI_ELEMENT_SECTION )
        {
            const char* name;

            ContentIni_Trim(element._section.name);
            name = element._section.name;
            section_inv_unknown = NULL;
            /* [kept.<section>] is <section>'s lines, held by an earlier load
             * (torirs_server_save_kept.h). They are placed once the whole
             * file is read (save_load_held), around what the regular
             * sections loaded wherever in the file those are. */
            if( strncmp(name, "kept.", 5) == 0 )
            {
                snprintf(load.section, sizeof(load.section), "%s", name + 5);
                section = SAVE_HELD;
                continue;
            }
            snprintf(load.section, sizeof(load.section), "%s", name);
            if( strcmp(name, "player") == 0 )
                section = SAVE_PLAYER;
            else if( strcmp(name, "sailing") == 0 )
                section = SAVE_SAILING;
            else if( strcmp(name, "chat") == 0 )
                section = SAVE_CHAT;
            else if( strcmp(name, "friendchat") == 0 )
            {
                section = SAVE_FRIENDCHAT;
                player->friendchat_saved = 1;
            }
            else if( strcmp(name, "appearance") == 0 )
                section = SAVE_APPEARANCE;
            else if( strcmp(name, "stats") == 0 )
                section = SAVE_STATS;
            else if( strcmp(name, "inv") == 0 )
                section = SAVE_INV;
            else if( strcmp(name, "worn") == 0 )
                section = SAVE_WORN;
            else if( strcmp(name, "bank") == 0 )
                section = SAVE_BANK;
            else if( strcmp(name, "inv_var") == 0 )
                section = SAVE_INV_VAR;
            else if( strcmp(name, "worn_var") == 0 )
                section = SAVE_WORN_VAR;
            else if( strcmp(name, "bank_var") == 0 )
                section = SAVE_BANK_VAR;
            else if( strcmp(name, "varps") == 0 )
                section = SAVE_VARPS;
            else if( strcmp(name, "poh") == 0 )
                section = SAVE_POH;
            else if( strcmp(name, "random") == 0 )
                section = SAVE_RANDOM;
            else if( strcmp(name, "clock") == 0 )
                section = SAVE_CLOCK;
            else if( strcmp(name, "poh_rooms") == 0 )
                section = SAVE_POH_ROOMS;
            else if( strcmp(name, "poh_decorations") == 0 )
                section = SAVE_POH_DECORATIONS;
            else if( strncmp(name, "container_var.", 14) == 0 )
            {
                section = SAVE_CONTAINER_VAR;
                section_inv = ToriRSServer_SaveId(TORIRSSERVER_PACK_INV, load.section + 14);
                if( section_inv == TORIRSSERVER_SAVE_ID_UNKNOWN )
                    section_inv_unknown = load.section + 14;
                section_row = section_inv < 0 ? NULL
                                              : ToriRSServer_ContainerResolve(
                                                    player->world, player, (int32_t)section_inv);
            }
            else if( strncmp(name, "container.", 10) == 0 )
            {
                /*
                 * Resolve-or-create, exactly as a script naming the container
                 * would: the row does not exist on a fresh login, and the save
                 * is what brings it back. An inv the cache no longer sizes
                 * resolves to NULL and its rows are skipped, which is the same
                 * "a key this server does not know is ignored" rule the rest of
                 * the format has.
                 */
                section = SAVE_CONTAINER;
                section_inv = ToriRSServer_SaveId(TORIRSSERVER_PACK_INV, load.section + 10);
                if( section_inv == TORIRSSERVER_SAVE_ID_UNKNOWN )
                    section_inv_unknown = load.section + 10;
                section_row = section_inv < 0 ? NULL
                                              : ToriRSServer_ContainerResolve(
                                                    player->world, player, (int32_t)section_inv);
            }
            else
                section = SAVE_NONE; /* a section from a newer server */
            continue;
        }
        if( element.kind != INI_ELEMENT_KEYVAL )
            continue;

        /* 3rd/ini does not trim — see ContentIni_Trim. */
        ContentIni_Trim(element._keyval.name);
        ContentIni_Trim(element._keyval.value);
        key = element._keyval.name;
        value = element._keyval.value;

        switch( section )
        {
        case SAVE_CLOCK:
            if( strcmp(key, "map_clock") == 0 )
                checkpoint_clock = atoi(value);
            break;
        case SAVE_RANDOM:
            if( strcmp(key, "engine") == 0 )
                player->random.engine = (uint32_t)strtoul(value, NULL, 10);
            else if( strcmp(key, "script") == 0 )
                player->random.script = (uint64_t)strtoull(value, NULL, 10);
            else if( strcmp(key, "seeded") == 0 )
                player->random.seeded = (uint8_t)(atoi(value) != 0);
            break;
        case SAVE_CHAT:
            /*
             * Out of range keeps the default, the same rule
             * `client_layout_mode` follows: a save is a text file and can be
             * hand-edited, and these three reach the client inside
             * CHAT_FILTER_SETTINGS as bytes it indexes with. `public` has the
             * fourth HIDE value; the other two have three each.
             */
            if( strcmp(key, "public") == 0 )
            {
                int mode = atoi(value);

                if( mode >= 0 && mode <= 3 )
                    player->saved_chat_public_mode = mode;
            }
            else if( strcmp(key, "private") == 0 )
            {
                int mode = atoi(value);

                if( mode >= TORIRSSERVER_CHAT_PRIVATE_ON &&
                    mode <= TORIRSSERVER_CHAT_PRIVATE_OFF )
                    player->saved_chat_private_mode = mode;
            }
            else if( strcmp(key, "trade") == 0 )
            {
                int mode = atoi(value);

                if( mode >= 0 && mode <= 2 )
                    player->saved_chat_trade_mode = mode;
            }
            break;
        case SAVE_FRIENDCHAT:
            /* Range checks are the service's (ToriRSServer_FriendchatLogin):
             * an out-of-range rank keeps the default there. */
            if( strcmp(key, "enabled") == 0 )
                player->friendchat_saved_enabled = atoi(value) != 0;
            else if( strcmp(key, "prefix37") == 0 )
                player->friendchat_saved_prefix37 = (int64_t)strtoll(value, NULL, 10);
            else if( strcmp(key, "enter") == 0 )
                player->friendchat_saved_enter = atoi(value);
            else if( strcmp(key, "talk") == 0 )
                player->friendchat_saved_talk = atoi(value);
            else if( strcmp(key, "kick") == 0 )
                player->friendchat_saved_kick = atoi(value);
            else if( strcmp(key, "channel") == 0 )
                snprintf(player->friendchat_saved_channel, sizeof(player->friendchat_saved_channel),
                         "%s", value);
            break;
        case SAVE_SAILING:
            if( strcmp(key, "shore") == 0 )
                sscanf(value, "%d %d %d", &player->sailing.shore_x,
                       &player->sailing.shore_z, &player->sailing.shore_level);
            else if( strcmp(key, "aboard") == 0 )
                sscanf(value, "%d %d %d", &player->sailing.aboard_slot,
                       &player->sailing.deck_x, &player->sailing.deck_z);
            else
            {
                int slot = 0, hotspot = 0;
                if( sscanf(key, "boat%d", &slot) == 1 && slot >= 1 && slot <= 5 )
                {
                    struct ToriRSServerSavedBoat* boat = &player->sailing.boats[slot - 1];
                    if( sscanf(value, "%d %d %d %d %d %d %d %d %d", &boat->config_id,
                        &boat->fine_x, &boat->fine_z, &boat->angle, &boat->hp,
                        &boat->name_descriptor, &boat->name_noun, &boat->anchored,
                        &boat->motes) != 9 ) memset(boat, 0, sizeof(*boat));
                }
                else if( sscanf(key, "resource%d_%d", &slot, &hotspot) == 2 &&
                         slot >= 1 && slot <= 5 && hotspot >= 0 && hotspot < 13 )
                    sscanf(value, "%d %d", &player->sailing.boats[slot - 1].resources[hotspot][0],
                           &player->sailing.boats[slot - 1].resources[hotspot][1]);
            }
            break;
        case SAVE_PLAYER:
            if( strcmp(key, "version") == 0 )
                version = atoi(value);
            /* `name` is the account, as the file is named; a save from before
             * display names shows it. `display_name`, written after it, is the
             * name the player set on Tutorial Island. */
            else if( strcmp(key, "name") == 0 || strcmp(key, "display_name") == 0 )
                snprintf(player->display_name, sizeof(player->display_name), "%s", value);
            else if( strcmp(key, "x") == 0 )
                player->x = atoi(value);
            else if( strcmp(key, "z") == 0 )
                player->z = atoi(value);
            else if( strcmp(key, "level") == 0 )
                player->level = atoi(value);
            else if( strcmp(key, "run_energy") == 0 )
                player->run_energy = atoi(value);
            else if( strcmp(key, "run_toggle") == 0 )
                player->run_toggle = atoi(value);
            else if( strcmp(key, "tolerance") == 0 )
            {
                /* A malformed line keeps the fresh state: the first tick
                 * centres both regions on the player and starts counting. */
                if( sscanf(value, "%d %d %d %d %d %d %d", &player->tolerance_x[0],
                           &player->tolerance_z[0], &player->tolerance_level[0],
                           &player->tolerance_x[1], &player->tolerance_z[1],
                           &player->tolerance_level[1], &player->tolerance_ticks) == 7 )
                    player->tolerance_set = 1;
                else
                    player->tolerance_ticks = 0;
            }
            else if( strcmp(key, "client_layout_mode") == 0 )
            {
                int mode = atoi(value);

                /* Display-panel Fixed / Resizable Classic / Resizable Modern.
                 * Out-of-range keeps the init default (resizable classic). */
                if( mode >= 0 && mode <= 2 )
                    player->client_layout_mode = mode;
            }
            /* `prayer_active` was a saved bitmask until prayer became
             * content. The varbits carry it now and they ride the saved varps,
             * so an old save's line is ignored rather than migrated — reading
             * it would restore prayers the varps already disagree about. */
            /* An unknown key is a save from a newer server. Skipping it is the
             * whole reason this is a text format. */
            break;

        case SAVE_APPEARANCE:
            if( strcmp(key, "gender") == 0 )
            {
                int gender = atoi(value);

                /* Anything else keeps the init default. A save is a file on
                 * disk and can be hand-edited; a third gender would reach the
                 * wire as a byte the client indexes an array with. */
                if( gender == 0 || gender == 1 )
                    player->gender = gender;
            }
            else if( strncmp(key, "kit", 3) == 0 )
            {
                int wearpos = atoi(key + 3);

                if( wearpos >= 0 && wearpos < TORIRSSERVER_APPEARANCE_SLOTS )
                    player->appearance_kit[wearpos] = atoi(value);
            }
            else if( strcmp(key, "colours") == 0 )
            {
                const char* scan = value;

                for( int i = 0; i < TORIRSSERVER_APPEARANCE_COLOURS && *scan; i++ )
                {
                    player->body_colour[i] = (int)strtol(scan, (char**)&scan, 10) & 0xff;
                    while( *scan == ' ' )
                        scan++;
                }
            }
            /* Same rule as [player]: an unknown key is a newer server's. */
            break;

        case SAVE_STATS:
        {
            int stat = atoi(key);
            int a = 1;
            int b = 1;
            int c = 0;
            int boosted;
            int xp;
            int n;

            if( stat < 0 || stat >= TORIRSSERVER_STAT_COUNT )
            {
                g_load_stats.dropped++;
                break;
            }
            n = sscanf(value, "%d %d %d", &a, &b, &c);
            if( n == 3 )
            {
                /* Legacy `<level> <boosted> <xp_tenths>` — ignore stored level;
                 * base is derived from XP (LostCity PlayerLoading). */
                boosted = b;
                xp = c;
            }
            else if( n == 2 )
            {
                boosted = a;
                xp = b;
            }
            else
            {
                g_load_stats.dropped++;
                break;
            }
            /* Clamped on the way in as well as at every grant: the file is
             * hand-editable text, and a total outside the range would put the
             * player somewhere `ToriRSServer_CombatAddXp` can never take them. */
            xp = ToriRSServer_CombatClampXp(xp);
            player->stat_xp_tenths[stat] = xp;
            player->stat_level[stat] = ToriRSServer_CombatLevelForXp(xp / 10);
            player->stat_boosted[stat] = boosted;
            break;
        }

        case SAVE_HELD:
            save_lines_push(&load.held, load.section, key, value);
            break;

        case SAVE_INV:
            load_item(&load, player->inv, TORIRSSERVER_INV_SLOTS, NULL, 0, key, value);
            break;
        case SAVE_WORN:
            load_item(&load, player->worn, TORIRSSERVER_WORN_SLOTS, NULL, 0, key, value);
            break;
        case SAVE_BANK:
            if( player->bank.slots && player->bank.size > 0 )
                load_item(&load, player->bank.slots, player->bank.size, NULL, 1, key, value);
            else
                save_load_keep(&load, key, value, SAVE_KEPT_NO_BANK, "section", "bank");
            break;
        case SAVE_INV_VAR:
            load_item_var(&load, player->inv, TORIRSSERVER_INV_SLOTS, key, value);
            break;
        case SAVE_WORN_VAR:
            load_item_var(&load, player->worn, TORIRSSERVER_WORN_SLOTS, key, value);
            break;
        case SAVE_BANK_VAR:
            if( player->bank.slots && player->bank.size > 0 )
                load_item_var(&load, player->bank.slots, player->bank.size, key, value);
            else
                save_load_keep(&load, key, value, SAVE_KEPT_NO_BANK, "section", "bank_var");
            break;

        /* An inv the content names but cannot make a container of (it states
         * no size) is held, as an unknown one is: it was dropped. A `null`
         * inv names nothing, and its lines have nowhere to go. */
        case SAVE_CONTAINER:
            if( section_inv_unknown )
                save_load_keep(&load, key, value, SAVE_KEPT_UNKNOWN, "inv", section_inv_unknown);
            else if( section_row && section_row->items )
                load_item(&load, section_row->items, section_row->slots, section_row, 0, key,
                          value);
            else if( section_inv >= 0 )
                save_load_keep(&load, key, value, SAVE_KEPT_NO_CONTAINER, "inv",
                               load.section + 10);
            break;
        case SAVE_CONTAINER_VAR:
            if( section_inv_unknown )
                save_load_keep(&load, key, value, SAVE_KEPT_UNKNOWN, "inv", section_inv_unknown);
            else if( section_row && section_row->items )
                load_item_var(&load, section_row->items, section_row->slots, key, value);
            else if( section_inv >= 0 )
                save_load_keep(&load, key, value, SAVE_KEPT_NO_CONTAINER, "inv",
                               load.section + 14);
            break;

        case SAVE_VARPS:
        {
            int varp = ToriRSServer_SaveId(TORIRSSERVER_PACK_VARP, key);

            if( varp == TORIRSSERVER_SAVE_ID_UNKNOWN )
                save_load_keep(&load, key, value, SAVE_KEPT_UNKNOWN, "varp", key);
            else if( varp >= 0 && ToriRSServer_VarpSlot(varp) < 0 )
                g_load_stats.dropped++;
            else if( varp >= 0 && !save_varp_kept(varp, load.checkpoint) )
            {
                /* Held, not set: the writer would not keep it, so setting it
                 * made this load a player its own next save is not. Held by
                 * its name, as every key of a save is spelled. */
                char held_name[32];
                const char* spelled =
                    ToriRSServer_SaveName(TORIRSSERVER_PACK_VARP, varp, held_name, sizeof(held_name));

                save_load_keep(&load, spelled, value, SAVE_KEPT_NOT_PERM, "varp", spelled);
                break;
            }
            if( ToriRSServer_VarpSlot(varp) >= 0 )
            {
                int const slot = ToriRSServer_VarpSlot(varp);

                load.varp_loaded[slot / 8] |= (uint8_t)(1u << (slot % 8));
                ToriRSServer_VarpPut(player, varp, (int32_t)atoi(value));
            }
            break;
        }

        case SAVE_POH:
            if( strcmp(key, "schema_version") == 0 )
                poh_version = atoi(value);
            else if( strcmp(key, "owns_house") == 0 )
                ToriRSServer_PohSet(&player->poh, TORIRSSERVER_POH_FIELD_OWNS_HOUSE, atoi(value));
            else if( strcmp(key, "location") == 0 )
                ToriRSServer_PohSet(&player->poh, TORIRSSERVER_POH_FIELD_LOCATION, atoi(value));
            else if( strcmp(key, "style") == 0 )
                ToriRSServer_PohSet(&player->poh, TORIRSSERVER_POH_FIELD_STYLE, atoi(value));
            else if( strcmp(key, "locked") == 0 )
                ToriRSServer_PohSet(&player->poh, TORIRSSERVER_POH_FIELD_LOCKED, atoi(value));
            else if( strcmp(key, "door_mode") == 0 )
                ToriRSServer_PohSet(&player->poh, TORIRSSERVER_POH_FIELD_DOOR_MODE, atoi(value));
            else if( strcmp(key, "teleport_inside") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_TELEPORT_INSIDE, atoi(value));
            else if( strcmp(key, "default_build_mode") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_DEFAULT_BUILD_MODE, atoi(value));
            else if( strcmp(key, "grid_size") == 0 )
                ToriRSServer_PohSet(&player->poh, TORIRSSERVER_POH_FIELD_GRID_SIZE, atoi(value));
            else if( strcmp(key, "servant_type") == 0 )
                ToriRSServer_PohSet(&player->poh, TORIRSSERVER_POH_FIELD_SERVANT_TYPE, atoi(value));
            else if( strcmp(key, "servant_paid") == 0 )
                ToriRSServer_PohSet(&player->poh, TORIRSSERVER_POH_FIELD_SERVANT_PAID, atoi(value));
            else if( strcmp(key, "servant_last_task") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_SERVANT_LAST_TASK, atoi(value));
            else if( strcmp(key, "money_bag") == 0 )
                ToriRSServer_PohSet(&player->poh, TORIRSSERVER_POH_FIELD_MONEY_BAG, atoi(value));
            else if( strcmp(key, "family_crest") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_FAMILY_CREST, atoi(value));
            else if( strcmp(key, "head_trophies") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_HEAD_TROPHIES, atoi(value));
            else if( strcmp(key, "fish_trophies") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_FISH_TROPHIES, atoi(value));
            else if( strcmp(key, "spice_red") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_SPICE_RED, atoi(value));
            else if( strcmp(key, "spice_orange") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_SPICE_ORANGE, atoi(value));
            else if( strcmp(key, "spice_brown") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_SPICE_BROWN, atoi(value));
            else if( strcmp(key, "spice_yellow") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_SPICE_YELLOW, atoi(value));
            else if( strcmp(key, "tip_coins") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_TIP_COINS, atoi(value));
            else if( strcmp(key, "tip_platinum") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_TIP_PLATINUM, atoi(value));
            else if( strcmp(key, "tip_notify") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_TIP_NOTIFY, atoi(value));
            else if( strcmp(key, "tip_auto_bank") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_TIP_AUTO_BANK, atoi(value));
            else if( strcmp(key, "treasure_coins") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_TREASURE_COINS, atoi(value));
            else if( strcmp(key, "treasure_ready_minute") == 0 )
                ToriRSServer_PohSet(&player->poh,
                                TORIRSSERVER_POH_FIELD_TREASURE_READY_MINUTE,
                                atoi(value));
            else if( strcmp(key, "boss_jars") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_BOSS_JARS, atoi(value));
            else if( strcmp(key, "dummy_variants") == 0 )
                ToriRSServer_PohSet(
                    &player->poh, TORIRSSERVER_POH_FIELD_DUMMY_VARIANTS, atoi(value));
            else if( strcmp(key, "games_prize_coins") == 0 )
                ToriRSServer_PohSet(&player->poh,
                                TORIRSSERVER_POH_FIELD_GAMES_PRIZE_COINS,
                                atoi(value));
            else if( strcmp(key, "style_unlocks") == 0 )
                ToriRSServer_PohSet(&player->poh,
                                TORIRSSERVER_POH_FIELD_STYLE_UNLOCKS,
                                atoi(value));
            break;

        case SAVE_POH_ROOMS:
        case SAVE_POH_DECORATIONS:
            /* Applied when the whole file is read: save_load_house. */
            save_lines_push(&load.house, load.section, key, value);
            break;

        case SAVE_NONE:
        default:
            break;
        }
    }

    /* The reader stops at a line it cannot hold (a key or section name over
     * 3rd/ini's bound) and everything after it is lost to this load. The
     * writer asserts every name fits (save_assert_key), so this is a save
     * edited by hand or written by another tool -- said, not passed over. */
    if( read != TORI_INI_ERR_NONE && g_load_stats.read_error == 0 )
    {
        g_load_stats.read_error = read;
        g_load_stats.read_offset = (unsigned)reader.offset;
    }
    if( read != TORI_INI_ERR_NONE )
        fprintf(stderr,
                "torirsserver: %s stopped reading at byte %u (ini error %d): every line "
                "after it was ignored\n",
                path, (unsigned)reader.offset, read);
    if( version > TORIRSSERVER_SAVE_VERSION )
        fprintf(stderr,
                "torirsserver: %s is version %d and this server writes %d — fields this "
                "server does not know were ignored\n",
                path, version, TORIRSSERVER_SAVE_VERSION);
    if( poh_version > TORIRSSERVER_POH_SCHEMA_VERSION )
        fprintf(stderr,
                "torirsserver: %s has POH schema %d and this server writes %d — "
                "unknown POH fields were ignored\n",
                path, poh_version, TORIRSSERVER_POH_SCHEMA_VERSION);
    save_load_held(&load);
    save_load_house(&load);
    save_report_print(player, &load.report);
    save_load_free(&load);
    if( !ToriRSServer_PohValidate(&player->poh) )
    {
        fprintf(stderr, "torirsserver: %s contains an invalid POH record; using an empty house\n",
                path);
        /* The whole [poh], settings and all: a loss the player does not see. */
        g_load_stats.dropped++;
        ToriRSServer_PohInit(&player->poh);
    }
    /* Only a checkpoint carries [clock] (a logout save never does). */
    if( checkpoint_clock >= 0 )
        checkpoint_restore_clock(player, checkpoint_clock, path);
    return 1;
}
