#ifndef V4_PLATFORM_WEB_BROWSER_READS_H
#define V4_PLATFORM_WEB_BROWSER_READS_H

/*
 * What C asks of the page's reads.js, and how the answers come back. The bodies are in
 * lib_reads.js.
 *
 * Each request has a number. Everything that it needs is copied in the call. Its answer waits on
 * the page's side until C takes it: BrowserReads_NextAnswer, then BrowserReads_TakeBytes once. So
 * the page never writes into the heap by itself.
 */
#include <stdint.h>

enum BrowserFile
{
    BROWSER_FILE_SERVED,      /* beside the page: the server's copy counts */
    BROWSER_FILE_PLAYER_DATA, /* the player's: kept in this browser and nowhere else */
    BROWSER_FILE_DERIVED,     /* made from the cache, and kept with it */
    BROWSER_FILE_WORLD,       /* of the game server's web port, below /: a server of 2004 has the
                                 instruments of its songs there */
};

/* The cache: it is kept under `folder`, the manifest's folder for it, as v3 keeps it; `url`: its
 * JS5 server's WebSocket. */
void
BrowserReads_OpenCache(
    char const* folder,
    char const* url,
    int revision);
/* Or that of a server of 2004: its tables are dat1's, and table 0 its archives. */
void
BrowserReads_OpenOldCache(
    char const* name,
    char const* url);
enum BrowserGroups
{
    BROWSER_GROUPS_READ,  /* `count` uint32 sizes (0: nobody has it), then the containers */
    BROWSER_GROUPS_BRING, /* into this browser, where they are not; the answer is how many are here
                           */
    /* Of those that this browser has, each that has another CRC now is brought anew. For whoever
     * reads the store by himself and tests nothing: the background thread. */
    BROWSER_GROUPS_RENEW
};
/* Groups of a table as the disk numbers it (255: the lists), each with its CRC. A copy in the
 * browser is taken if it has that CRC, else the server is asked. CRC 0: always from the server, and
 * not kept. The answer's `value` for the list of a table that has come from the server: 1. */
void
BrowserReads_StartGroups(
    int number,
    int table,
    int const* groups,
    uint32_t const* crcs,
    int count,
    enum BrowserGroups how);
void
BrowserReads_StartFile(
    int number,
    enum BrowserFile kind,
    char const* path);
void
BrowserReads_StartWrite(
    int number,
    enum BrowserFile kind,
    char const* path,
    void const* bytes,
    int size);
/* A screenshot, kept in the browser. Nobody waits for it. */
void
BrowserReads_SaveScreenshot(
    char const* path,
    void const* bytes,
    int size);
/* What a plugin asks about the screenshots kept in the browser: `verb` and what belongs to it, as
 * v3's Task has them (plugin/task_plugin_io.h, CreateTask_PluginFiles). The answer is text. */
void
BrowserReads_StartScreenshotsRequest(
    int number,
    char const* verb,
    char const* body,
    int size);
/* A form to the account server. */
void
BrowserReads_StartPost(
    int number,
    char const* url,
    char const* form);

/* The oldest one: its number, or 0: there is none. `size`: of its bytes; -1: it failed. `value`:
 * the number that is its answer, if that is what was asked for. */
int
BrowserReads_NextAnswer(
    int* size,
    int* value);
/* Of the one that _NextAnswer named, into `to`, which has `size` bytes; NULL: nobody wants them.
 * Then it is gone. */
void
BrowserReads_TakeBytes(void* to);

#endif
