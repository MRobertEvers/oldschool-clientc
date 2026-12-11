#ifndef TORIRSSERVER_TORIRS_SPAWN_TEXT_H
#define TORIRSSERVER_TORIRS_SPAWN_TEXT_H

/*
 * The `.spawn` text: where the world's npcs and ground objs stand. The ONE
 * parser of the grammar, shared by the game server's loader
 * (torirs_server_content.c, ToriRSServer_ContentLoadSpawnsWithLanes) and the
 * server's packer (src/torirspack/torirspack_mapspawns.c, the `mapspawns`
 * index). It depends on nothing but libc: names are resolved, rows kept and
 * errors reported through callbacks the caller supplies.
 *
 *     ==== NPC ====
 *     cook                         3208 3213 0
 *
 *     ==== NPC event=halloween2026 ====
 *     hw18_boy                     2965 3210 0
 *
 *     ==== OBJ ====
 *     bones                        3210 3215 0 28
 *
 * Names rather than ids, and absolute world tiles rather than a square-local
 * pair. A name that does not resolve is an error: a spawn was the last place
 * in this tree carrying a bare id, so it was the last place a cache bump could
 * silently repoint at a different creature.
 *
 * `#<id>` is the numeric escape the map editor writes (it holds cache display
 * names, not pack symbols). It is explicit (a leading `#`) rather than "digits
 * mean id", so a pack symbol that happens to be numeric is never shadowed.
 *
 * A row whose name starts with `-` is a SUPPRESSION (docs/MAPED_DESIGN.html
 * #placement): it names a spawn some other file makes, and every spawn of that
 * npc/obj on that tile and level is removed once all files are merged
 * (ToriRSSpawnText_Suppress). The key is (kind, id, x, z, level); an obj
 * suppression's count, if stated, is ignored.
 *
 * A row under `==== NPC event=<name> ====` carries the event name's index in
 * the caller's ToriRSSpawnEvents and stands only while that world event is on.
 * Names are interned in the order their first header is read, across every
 * file the caller parses into the same table.
 *
 * ORDER. The server's roster is the merge of every file in walk order
 * (ToriRSSpawnText_Walk: sorted by name, directories recursed in place), each
 * file's rows in line order, less what the suppressions remove (compacted, so
 * the order of the rest is kept). A roster entry's index is what an npc
 * standing for it remembers (`ToriRSServerNpc.static_spawn`), the window sync
 * stands entries up in that order (so it decides npc slots), and ground objs
 * are added in obj order (so it decides ground slots and the order of a stack
 * on one tile). Anything that rebuilds these tables must keep that order.
 */

#include <stdint.h>

/* ---- the rows the server keeps ------------------------------------------- */

struct ToriRSServerMapNpcSpawn
{
    int npc_id;
    int x, z, level; /* absolute tile */
    /* -1: always stands. Otherwise an index into ToriRSServer_ContentEventName:
     * the row sat under `==== NPC event=<name> ====` and stands only while that
     * world event is on (srv->world_events). */
    int event;
};

struct ToriRSServerMapObjSpawn
{
    int obj_id;
    int count;
    int x, z, level;
};

/* ---- the parser ---------------------------------------------------------- */

enum
{
    TORIRS_SPAWN_EVENT_MAX = 32,
    TORIRS_SPAWN_EVENT_NAME = 32,
};

/** The world-event names sections are tagged with; a row's `event` indexes
 *  `names`. Zero it to start. */
struct ToriRSSpawnEvents
{
    int count;
    char names[TORIRS_SPAWN_EVENT_MAX][TORIRS_SPAWN_EVENT_NAME];
};

/** `name`'s index, added at the end when absent; -1 when the table is full or
 *  the name is not 1..TORIRS_SPAWN_EVENT_NAME-1 characters. */
int
ToriRSSpawnText_EventIntern(
    struct ToriRSSpawnEvents* events,
    const char* name);

enum ToriRSSpawnKind
{
    TORIRS_SPAWN_NPC = 0,
    TORIRS_SPAWN_OBJ = 1,
};

/** A `-name x z level` row. `matched` is set by ToriRSSpawnText_Suppress. */
struct ToriRSSpawnSuppression
{
    int is_obj;
    int id;
    int x, z, level;
    int matched;
};

/**
 * What ToriRSSpawnText_ParseFile calls. Every callback but `id_known` is
 * required. `path` and `line` (1-based) say where each row or error came from.
 */
struct ToriRSSpawnTextReader
{
    void* user;
    /** A name's id, or -1 when it is not a record of `kind`. */
    int (*resolve)(
        void* user,
        enum ToriRSSpawnKind kind,
        const char* name);
    /** Optional: 1 when `#<id>` names a record of `kind`. NULL: any id >= 0. */
    int (*id_known)(
        void* user,
        enum ToriRSSpawnKind kind,
        int id);
    /** Completes "`<name>` is not %s" for an unresolved name, per kind. */
    const char* unknown[2];
    /** One error. `message` is whole: "<path>:<line>: ...\n". */
    void (*error)(
        void* user,
        const char* path,
        int line,
        const char* message);
    void (*npc)(
        void* user,
        const char* path,
        int line,
        const struct ToriRSServerMapNpcSpawn* row);
    void (*obj)(
        void* user,
        const char* path,
        int line,
        const struct ToriRSServerMapObjSpawn* row);
    void (*suppression)(
        void* user,
        const char* path,
        int line,
        const struct ToriRSSpawnSuppression* row);
    /** Where `event=` names are interned. */
    struct ToriRSSpawnEvents* events;
};

/**
 * Parse one `.spawn` file: each row through the reader's callbacks, in line
 * order. A malformed line is one `error` and is skipped; the rest of the file
 * still parses. Returns 1, or 0 when the file does not open (nothing is
 * reported: the server's walk only hands over files it found).
 */
int
ToriRSSpawnText_ParseFile(
    const struct ToriRSSpawnTextReader* reader,
    const char* path);

/**
 * Every `*.spawn` under `dir`, in the order the server merges them: each
 * directory's entries sorted by strcmp of the name, a subdirectory walked in
 * its place, names starting with `.` skipped. `file` gets `<dir>/<rel>`. A
 * directory that does not open contributes nothing.
 */
void
ToriRSSpawnText_Walk(
    const char* dir,
    void (*file)(
        void* user,
        const char* path),
    void* user);

/**
 * Apply `supps` to the merged tables in place, once: a spawn matching any
 * suppression's (kind, id, x, z, level) is removed, the rest keep their
 * order. The first suppression that matches a spawn is marked `matched`.
 * Returns the spawns removed; with no suppressions nothing is touched.
 */
int
ToriRSSpawnText_Suppress(
    struct ToriRSServerMapNpcSpawn* npcs,
    int* npc_count,
    struct ToriRSServerMapObjSpawn* objs,
    int* obj_count,
    struct ToriRSSpawnSuppression* supps,
    int supp_count);

#endif
