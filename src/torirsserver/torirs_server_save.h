#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_SAVE_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_SAVE_H

/*
 * Player persistence, as an ini file per player.
 *
 * The player pool is what made this possible: `struct ToriRSServerPlayer` used to be
 * a field inside the server struct, tangled with the connection and the world,
 * and *what is saveable is exactly that struct*. Splitting it out and saving it
 * are the same piece of work seen from two sides.
 *
 * Ini rather than a binary blob, and the reason is that a save file is content
 * a human has to be able to read and fix. A corrupt binary save is a bug report
 * with no evidence in it; a text one shows you the player standing inside a wall
 * with 3 hitpoints, and you can edit the line. It also means a save survives a
 * struct change: an unknown key is skipped and a missing one keeps its default,
 * so adding a field does not invalidate every existing save.
 *
 *   saves/<name>.ini            default; TORIRSSERVER_SAVES=dir overrides
 *
 * **What persists is content's decision, not the engine's.** A varp is written
 * only when its `.varp` config says `scope=perm` — LostCity's own rule, and the
 * field `ToriRSServerVarpDef.scope_perm` has been carried and unread since the
 * config reader was written. Anything undeclared is server bookkeeping and is
 * deliberately not saved, which is the same default the transmit gate uses.
 *
 * **Records are saved by NAME, never by id** (docs/PACK_REVCONFIG.md, "Names,
 * not ids, in saves"): a varp, an obj, an inv and a dbrow are written as the
 * name the content's tables give them. An id the server assigned is free to
 * move between builds; a name is what a character keeps. A save written before
 * names (a number where the name goes) still loads, through the tables the
 * server booted with, and the next write spells it by name.
 */

#include "torirs_server_content.h"
#include "torirs_server_save_kept.h"
#include "torirs_server_savefile.h"

#include <stddef.h>
#include <stdint.h>

struct ToriRSServerPlayer;

/**
 * Write the player. Returns 1 on success.
 *
 * Creates the save directory if it does not exist. Writes to a temporary file
 * and renames, so a crash mid-write leaves the previous save intact rather than
 * a truncated one — which for a save file is the difference between losing a
 * session and losing a character.
 */
int
ToriRSServer_SavePlayer(
    const struct ToriRSServerPlayer* player,
    const char* path);

/**
 * Where a composed save goes instead of straight to disk.
 *
 * `text` (length `len`, NUL-terminated) is a ToriMem_ServerPlayers() block the
 * sink now owns; `account` names the save's owner (its ordering key) and
 * `path` where it belongs. The standalone host installs one that hands the
 * write to its blocking-call pool, so a logout costs the tick no disk IO; with
 * none installed SavePlayer writes before it returns, which is what the
 * embedded world, scriptrun and the selftests want. Checkpoints always write
 * before returning: their callers read the result back.
 */
typedef void (*ToriRSServerSaveSink)(
    void* ctx,
    const char* account,
    const char* path,
    char* text,
    size_t len);

void
ToriRSServer_SaveSetSink(
    ToriRSServerSaveSink sink,
    void* ctx);

/**
 * Write the player as a quest-harness LEG CHECKPOINT. Returns 1 on success.
 *
 * The same serialiser as ToriRSServer_SavePlayer, plus every non-zero varp
 * whatever its scope and the player's own random stream (`[random]`), so a
 * leg resumed from it starts from the state the full run was in -- see
 * docs/quest_authoring/relay.md "Checkpoints". Loaded by the ordinary
 * ToriRSServer_LoadPlayer (a login whose save file is the checkpoint).
 */
int
ToriRSServer_SavePlayerCheckpoint(
    const struct ToriRSServerPlayer* player,
    const char* path);

/**
 * `<save dir>/checkpoints/<leg>.ini`, where `::checkpoint <leg>` writes.
 * Static storage. `leg` must be positive.
 */
const char*
ToriRSServer_CheckpointPath(int leg);

/**
 * Read the player back. Returns 1 when a save was loaded, 0 when there is none.
 *
 * **Call after ToriRSServer_WorldInit**, which seeds the defaults this overlays: a
 * missing key keeps whatever init put there, so a save written before a field
 * existed still loads. Returns 0 for an absent file, which is a new character
 * rather than an error.
 */
int
ToriRSServer_LoadPlayer(
    struct ToriRSServerPlayer* player,
    const char* path);

/** LoadPlayer's parse, from a save's bytes already in memory (a login whose
 *  file was read off the loop). `data` is not kept; `path` names it in
 *  messages. */
int
ToriRSServer_LoadPlayerFrom(
    struct ToriRSServerPlayer* player,
    const uint8_t* data,
    long size,
    const char* path);

/**
 * How a save spells record `id` of `kind`: its name exactly as its table has
 * it (a var's full spelling, `varp_torirs_bankpin_code`, never the bare
 * `bankpin_code`), `null` for a negative id,
 * or -- for an id no table names -- the number, which loads back the old way.
 * Returns `buf` or a table's own string; `buf` holds at least 16 bytes.
 */
const char*
ToriRSServer_SaveName(
    enum ToriRSServerPackKind kind,
    int id,
    char* buf,
    size_t buf_size);

/**
 * What the loads since the last reset met that the loaded player cannot show:
 * a save whose reader stopped early, or a line it dropped, loads
 * as a whole-looking player without those lines -- and a writer run over that
 * player would put the loss on disk. The save migration
 * (torirs_server_savemigrate.h) resets before each file and refuses to
 * rewrite one with either.
 */
struct ToriRSServerSaveLoadStats
{
    /** The TORI_INI_ERR_* the reader stopped on (every line after it was
     *  ignored); 0 when it read the whole file. */
    int read_error;
    /** Where it stopped, in bytes. */
    unsigned read_offset;
    /** Lines the load neither placed nor held: a key or value it could not
     *  read (an item line with no count, a stat line with one number), a
     *  varp this content has no slot for, or a [poh] that does not validate
     *  (the load gives the player an empty house). */
    int dropped;
    /** Tokens a rename table line resolved (ToriRSServer_SaveId). */
    int renames;
    /** Tokens written as a number: a save from before names. */
    int numeric;
    /** Of those, ours: named by the old-id record (port/save_old_ids.compack). */
    int old_ids;
};

void
ToriRSServer_SaveLoadStatsReset(void);

struct ToriRSServerSaveLoadStats
ToriRSServer_SaveLoadStatsGet(void);

/** What ToriRSServer_SaveId answers besides an id. */
enum
{
    /** `null`: the save says "none". */
    TORIRSSERVER_SAVE_ID_NULL = -1,
    /** A name this content does not have, under any name it was renamed to:
     *  the load holds the line (torirs_server_save_kept.h). */
    TORIRSSERVER_SAVE_ID_UNKNOWN = -2,
};

/**
 * The id a save's token names: a name spelled exactly as `kind`'s table spells
 * it, or a number (a save written before names). There is no matching with or
 * without a var's `varp_torirs_` prefix: `bankpin_code` is not
 * `varp_torirs_bankpin_code`. A name the content does not have is looked up in
 * its rename table (ToriRSServer_ContentRenamed, `<type> <old>=<new>`, old and
 * new both full spellings) before it is called unknown, and an unknown name's
 * line is kept.
 */
int
ToriRSServer_SaveId(
    enum ToriRSServerPackKind kind,
    const char* token);

#endif
