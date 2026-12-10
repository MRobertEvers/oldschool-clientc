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

/* `varp6402_bankpin_code` -> `bankpin_code`; NULL when the name carries no
 * var kind-and-id prefix. */
static const char*
save_var_base(const char* name)
{
    const char* c;

    if( strncmp(name, "varp", 4) != 0 && strncmp(name, "varb", 4) != 0 )
        return NULL;
    c = name + 4;
    if( !isdigit((unsigned char)*c) )
        return NULL;
    while( isdigit((unsigned char)*c) )
        c++;
    return *c == '_' && c[1] ? c + 1 : NULL;
}

int
ToriRSServer_SaveId(
    enum ToriRSServerPackKind kind,
    const char* token)
{
    int id;

    assert(token);
    if( strcmp(token, "null") == 0 )
        return TORIRSSERVER_SAVE_ID_NULL;
    if( save_token_is_number(token) )
        return atoi(token);
    id = ToriRSServer_ContentSymbol(kind, token);
    if( id >= 0 )
        return id;
    if( kind == TORIRSSERVER_PACK_VARP || kind == TORIRSSERVER_PACK_VARBIT )
    {
        /* Saved with the prefix, named without it now (or the reverse). */
        const char* base = save_var_base(token);

        if( base )
        {
            id = ToriRSServer_ContentSymbol(kind, base);
            if( id < 0 )
                id = ToriRSServer_ContentVarSymbol(kind, base);
        }
        else
            id = ToriRSServer_ContentVarSymbol(kind, token);
        if( id >= 0 )
            return id;
    }
    return TORIRSSERVER_SAVE_ID_UNKNOWN;
}

/* A token a load could not place: said once per line, and the line dropped,
 * never loaded into whatever record now holds an old id. */
static void
save_report_unknown(
    const struct ToriRSServerPlayer* player,
    const char* what,
    const char* token)
{
    fprintf(stderr, "torirsserver: save %s: %s '%s' is not in this content; dropped\n",
            player->account_name[0] ? player->account_name : "?", what, token);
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
     * are ever set, and -1 means "follow player/configs/appearance.enum"), and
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
    for( int varp = 0; varp < TORIRSSERVER_VARP_COUNT; varp++ )
    {
        const struct ToriRSServerVarpDef* def;
        char name[32];

        /* At its default (`varp_defaults`, else 0) it needs no line: the load
         * puts the default back first. A 0 on a varp whose default is -1 is a
         * value, and is written. */
        if( ToriRSServer_Varp(player, varp) == ToriRSServer_WorldVarpDefault(varp) )
            continue;
        def = ToriRSServer_ContentVarp(varp);
        if( !checkpoint && (!def || !def->scope_perm) )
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

static void
load_item(
    const struct ToriRSServerPlayer* player,
    struct ToriRSServerItem* slots,
    int slot_count,
    const char* key,
    const char* value)
{
    int slot = atoi(key);
    int obj_id = -1;
    int count = 0;
    char obj[128];

    if( slot < 0 || slot >= slot_count )
        return;
    if( sscanf(value, "%127s %d", obj, &count) != 2 )
        return;
    obj_id = ToriRSServer_SaveId(TORIRSSERVER_PACK_OBJ, obj);
    if( obj_id == TORIRSSERVER_SAVE_ID_UNKNOWN )
        save_report_unknown(player, "obj", obj);
    if( obj_id < 0 )
        return;
    /* A placeholder is saved at its count of 0 (write_items). */
    if( count <= 0 && !save_is_placeholder(obj_id) )
        return;
    slots[slot].obj_id = obj_id;
    slots[slot].count = count < 0 ? 0 : count;
}

static void
load_item_var(
    const struct ToriRSServerPlayer* player,
    struct ToriRSServerItem* slots,
    int slot_count,
    const char* key,
    const char* value)
{
    int slot = -1;
    int key_obj = -1;
    int val = 0;
    char obj[128];

    if( sscanf(key, "%d %127s", &slot, obj) != 2 )
        return;
    key_obj = ToriRSServer_SaveId(TORIRSSERVER_PACK_OBJ, obj);
    if( key_obj == TORIRSSERVER_SAVE_ID_UNKNOWN )
        save_report_unknown(player, "obj", obj);
    if( slot < 0 || slot >= slot_count || key_obj < 0 )
        return;
    val = atoi(value);
    ToriRSServer_ItemSetVar(&slots[slot], key_obj, val);
}

/* A `[container.<inv>]` section's inv: its name, or the id an older save
 * wrote. -1 (the section's rows are skipped) for one this content lacks. */
static int
save_section_inv(
    const struct ToriRSServerPlayer* player,
    const char* token)
{
    int inv = ToriRSServer_SaveId(TORIRSSERVER_PACK_INV, token);

    if( inv == TORIRSSERVER_SAVE_ID_UNKNOWN )
        save_report_unknown(player, "inv", token);
    return inv < 0 ? -1 : inv;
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
    struct ToriRSServerContainer* section_row = NULL;
    int version = 0;
    int poh_version = 0;
    int checkpoint_clock = -1;
    int read;


    assert(player);
    assert(data);
    assert(path);
    if( size <= 0 )
        return 0;

    /* Loading overlays a live player in selftests as well as a fresh login.
     * Clear the old house first so absent rows cannot survive from the previous
     * record. An absent save returned above and leaves the new-character
     * default alone. */
    ToriRSServer_PohInit(&player->poh);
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
            ContentIni_Trim(element._section.name);
            if( strcmp(element._section.name, "player") == 0 )
                section = SAVE_PLAYER;
            else if( strcmp(element._section.name, "sailing") == 0 )
                section = SAVE_SAILING;
            else if( strcmp(element._section.name, "chat") == 0 )
                section = SAVE_CHAT;
            else if( strcmp(element._section.name, "friendchat") == 0 )
            {
                section = SAVE_FRIENDCHAT;
                player->friendchat_saved = 1;
            }
            else if( strcmp(element._section.name, "appearance") == 0 )
                section = SAVE_APPEARANCE;
            else if( strcmp(element._section.name, "stats") == 0 )
                section = SAVE_STATS;
            else if( strcmp(element._section.name, "inv") == 0 )
                section = SAVE_INV;
            else if( strcmp(element._section.name, "worn") == 0 )
                section = SAVE_WORN;
            else if( strcmp(element._section.name, "bank") == 0 )
                section = SAVE_BANK;
            else if( strcmp(element._section.name, "inv_var") == 0 )
                section = SAVE_INV_VAR;
            else if( strcmp(element._section.name, "worn_var") == 0 )
                section = SAVE_WORN_VAR;
            else if( strcmp(element._section.name, "bank_var") == 0 )
                section = SAVE_BANK_VAR;
            else if( strcmp(element._section.name, "varps") == 0 )
                section = SAVE_VARPS;
            else if( strcmp(element._section.name, "poh") == 0 )
                section = SAVE_POH;
            else if( strcmp(element._section.name, "random") == 0 )
                section = SAVE_RANDOM;
            else if( strcmp(element._section.name, "clock") == 0 )
                section = SAVE_CLOCK;
            else if( strcmp(element._section.name, "poh_rooms") == 0 )
                section = SAVE_POH_ROOMS;
            else if( strcmp(element._section.name, "poh_decorations") == 0 )
                section = SAVE_POH_DECORATIONS;
            else if( strncmp(element._section.name, "container_var.", 14) == 0 )
            {
                section = SAVE_CONTAINER_VAR;
                section_inv = save_section_inv(player, element._section.name + 14);
                section_row = section_inv < 0 ? NULL
                                              : ToriRSServer_ContainerResolve(
                                                    player->world, player, (int32_t)section_inv);
            }
            else if( strncmp(element._section.name, "container.", 10) == 0 )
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
                section_inv = save_section_inv(player, element._section.name + 10);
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
                break;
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
                break;
            /* Clamped on the way in as well as at every grant: the file is
             * hand-editable text, and a total outside the range would put the
             * player somewhere `ToriRSServer_CombatAddXp` can never take them. */
            xp = ToriRSServer_CombatClampXp(xp);
            player->stat_xp_tenths[stat] = xp;
            player->stat_level[stat] = ToriRSServer_CombatLevelForXp(xp / 10);
            player->stat_boosted[stat] = boosted;
            break;
        }

        case SAVE_INV:
            load_item(player, player->inv, TORIRSSERVER_INV_SLOTS, key, value);
            break;
        case SAVE_WORN:
            load_item(player, player->worn, TORIRSSERVER_WORN_SLOTS, key, value);
            break;
        case SAVE_BANK:
            if( player->bank.slots && player->bank.size > 0 )
                load_item(player, player->bank.slots, player->bank.size, key, value);
            break;
        case SAVE_INV_VAR:
            load_item_var(player, player->inv, TORIRSSERVER_INV_SLOTS, key, value);
            break;
        case SAVE_WORN_VAR:
            load_item_var(player, player->worn, TORIRSSERVER_WORN_SLOTS, key, value);
            break;
        case SAVE_BANK_VAR:
            if( player->bank.slots && player->bank.size > 0 )
                load_item_var(player, player->bank.slots, player->bank.size, key, value);
            break;

        case SAVE_CONTAINER:
            if( section_row && section_row->items )
                load_item(player, section_row->items, section_row->slots, key, value);
            break;
        case SAVE_CONTAINER_VAR:
            if( section_row && section_row->items )
                load_item_var(player, section_row->items, section_row->slots, key, value);
            break;

        case SAVE_VARPS:
        {
            int varp = ToriRSServer_SaveId(TORIRSSERVER_PACK_VARP, key);

            if( varp == TORIRSSERVER_SAVE_ID_UNKNOWN )
                save_report_unknown(player, "varp", key);
            if( varp >= 0 && varp < TORIRSSERVER_VARP_COUNT )
                ToriRSServer_VarpPut(player, varp, (int32_t)atoi(value));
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
        {
            int slot = atoi(key);
            int dbrow;
            char row[128];
            int x;
            int z;
            int level;
            int rotation;
            int door_mask;

            if( slot != player->poh.room_count )
                break;
            if( sscanf(value, "%127s %d %d %d %d %d", row, &x, &z, &level,
                       &rotation, &door_mask) != 6 )
                break;
            dbrow = ToriRSServer_SaveId(TORIRSSERVER_PACK_DBROW, row);
            if( dbrow == TORIRSSERVER_SAVE_ID_UNKNOWN )
            {
                save_report_unknown(player, "dbrow", row);
                break;
            }
            ToriRSServer_PohRoomAdd(&player->poh, dbrow, x, z, level, rotation, door_mask);
            break;
        }

        case SAVE_POH_DECORATIONS:
        {
            int slot = atoi(key);
            int room;
            int hotspot;
            int furniture;
            char row[128];
            int rotation;
            int flags;

            if( slot != player->poh.decoration_count )
                break;
            if( sscanf(value, "%d %d %127s %d %d", &room, &hotspot, row,
                       &rotation, &flags) != 5 )
                break;
            furniture = ToriRSServer_SaveId(TORIRSSERVER_PACK_DBROW, row);
            if( furniture == TORIRSSERVER_SAVE_ID_UNKNOWN )
            {
                save_report_unknown(player, "dbrow", row);
                break;
            }
            ToriRSServer_PohDecorationSet(
                &player->poh, room, hotspot, furniture, rotation, flags);
            break;
        }

        case SAVE_NONE:
        default:
            break;
        }
    }

    /* The reader stops at a line it cannot hold (a key or section name over
     * 3rd/ini's bound) and everything after it is lost to this load. The
     * writer asserts every name fits (save_assert_key), so this is a save
     * edited by hand or written by another tool -- said, not passed over. */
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
    if( !ToriRSServer_PohValidate(&player->poh) )
    {
        fprintf(stderr, "torirsserver: %s contains an invalid POH record; using an empty house\n",
                path);
        ToriRSServer_PohInit(&player->poh);
    }
    /* Only a checkpoint carries [clock] (a logout save never does). */
    if( checkpoint_clock >= 0 )
        checkpoint_restore_clock(player, checkpoint_clock, path);
    return 1;
}
