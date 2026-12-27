#ifndef PLATFORM_IO_H
#define PLATFORM_IO_H

/*
 * The IO queue's platform seam.
 *
 * The architecture is [game -> IO Queue] :> [platform IO executor]. This header
 * is the ":>" -- what the game may call, with no opinion about who answers.
 *
 * There are exactly two executors and they share no code:
 *
 *   PlatformX_*    the desktop. A filesystem and sockets, answering
 *                  synchronously (platform/platform_x_io.c).
 *
 *   PlatformWeb_*  the browser. IndexedDB and fetch, answering after an await,
 *                  and written in JavaScript because that is the language with
 *                  the async facilities -- platform/platform_web_io.js, linked
 *                  with --js-library so its functions ARE these symbols.
 *
 * THERE IS NO PlatformX IN THE WEB BUILD. Not a renamed one, not a shim
 * forwarding to one: platform_x_io.c is not compiled for the web at all, and
 * every name it defines is absent from that module. The two implementations
 * carry different prefixes precisely so that a symbol from the wrong one is a
 * link error rather than something that silently resolves.
 *
 * Callers use the Platform_IO_* names below and get whichever executor their
 * platform builds. Nothing above this line names a platform -- app.c and
 * task_runner.h queue work; where the bytes come from is settled here, once.
 *
 * The runner uses exactly two of these per pass, and they are the seam:
 *
 *   Platform_IO_Pump     give the wire a turn, so answers that have arrived
 *                        land in their items (item->pending reaches 0).
 *                        Nothing to do in the browser, whose answers land on
 *                        their own between turns of the event loop.
 *   Platform_IO_Process  take this pass's batch (io->active). Answer what
 *                        can be answered now; put the rest on a wire and
 *                        mark each such item pending.
 *
 * An item's `pending` count is the whole of what the runner reads back.
 *
 * THE FRAME BUDGET (platform_io_budget.h): Platform_IO_BudgetWindow,
 * _BudgetScope, _Expedite, _BudgetHeld and _BudgetStats bound how much of a
 * frame the executor spends answering reads nothing on the main queue waits
 * for. Each executor keeps its own held list; the rules are that header's.
 *
 * DERIVED RECORDS (TORIRS_IOK_DERIVED_READ / _WRITE, asyncio.h). No new entry
 * point: LoadItem and Process carry them like every other kind. What each
 * executor promises:
 *
 *   PlatformX_*    <cache dir>.derived/<name>, beside the directory given to
 *                  InitCacheId, never inside it (TORIRS_DERIVED_DIR=<root>
 *                  moves it to <root>/<basename of that dir>/). Read inside
 *                  Process; write-then-rename with the pid in the temporary
 *                  name, so two clients on one cache never see a torn file.
 *                  An empty dir or "." stores nothing (reads absent, writes
 *                  fail). PlatformX_IO_DerivedStats counts what it did.
 *   PlatformWeb_*  IndexedDB database "<idb name>-derived", store "derived",
 *                  key "<cacheKey>|<name>", index by_cache; cleared with the
 *                  cache by ToriRS_IDB.clearCache (?cache_reset=1). Always
 *                  answered after an await; telemetry in
 *                  __torirs_io_telemetry.derived.
 *
 * Either may answer any read "absent" and any write "failed". A derived
 * record is an optimisation: its consumer must run correctly without it
 * (docs/archive/2026-11/CS2_JIT.md 4.8).
 *
 * MAP KEYS (platform/platform_map_keys.h). Each executor owns the key store of
 * the cache it was given in InitCacheId (made only for a cache whose map locs
 * are encrypted): the reads are TORIRS_IOK_MAP_KEY items like any other, the
 * game thread's two writes are plain calls --
 *
 *   Platform_IO_MapKeyPut      a REBUILD's key for a square (the packet
 *                              handler); persisted when it changes the key
 *   Platform_IO_MapKeyPersist  the square's key into the persisted store, for
 *                              a worker that answered NOT_RESIDENT for it
 *
 * and a keyed CACHE read whose bytes will not decrypt answers
 * TORIRS_IO_ERR_BAD_KEY and refuses that key in the store.
 */

#if defined(TORIRS_PLATFORM_WEB)
#include "platform/platform_web_io.h"

#define Platform_IO_New PlatformWeb_IO_New
#define Platform_IO_Free PlatformWeb_IO_Free
#define Platform_IO_InitDat2Disk PlatformWeb_IO_InitDat2Disk
#define Platform_IO_InitDat1Disk PlatformWeb_IO_InitDat1Disk
#define Platform_IO_InitConfigPath PlatformWeb_IO_InitConfigPath
#define Platform_IO_InitScriptPath PlatformWeb_IO_InitScriptPath
#define Platform_IO_InitIoServer PlatformWeb_IO_InitIoServer
#define Platform_IO_InitCacheId PlatformWeb_IO_InitCacheId
/* The browser build reads no wide-id cache (app_wide_ids_settle refuses one),
 * so its workers decode with the identity's table, the revision picked. */
#define Platform_IO_InitCacheRevision(px, rev) ((void)(px), (void)(rev))
#define Platform_IO_LoadItem PlatformWeb_IO_LoadItem
#define Platform_IO_Process PlatformWeb_IO_Process
#define Platform_IO_Pump PlatformWeb_IO_Pump
#define Platform_IO_ServerReachable PlatformWeb_IO_ServerReachable
#define Platform_IO_MapKeyPut PlatformWeb_IO_MapKeyPut
#define Platform_IO_MapKeyPersist PlatformWeb_IO_MapKeyPersist
#define Platform_IO_SetWorkerThread PlatformWeb_IO_SetWorkerThread
#define Platform_IO_WorkerDecodeStats PlatformWeb_IO_WorkerDecodeStats
#define Platform_IO_BudgetWindow PlatformWeb_IO_BudgetWindow
#define Platform_IO_BudgetScope PlatformWeb_IO_BudgetScope
#define Platform_IO_Expedite PlatformWeb_IO_Expedite
#define Platform_IO_BudgetHeld PlatformWeb_IO_BudgetHeld
#define Platform_IO_BudgetStats PlatformWeb_IO_BudgetStats
/* The browser's executor holds nothing, so it has nothing to filter. */
#define Platform_IO_SetHoldFilter(px, fn, ud) ((void)(px), (void)(fn), (void)(ud))
/* The browser's reads are slow on their own; it has no frame deferral. */
#define Platform_IO_SetFrameSource(px, frames) ((void)(px), (void)(frames))

/* The opaque handle. A browser's executor keeps its state on the JavaScript
 * side, so this is an identifier rather than a struct -- which is why nothing
 * anywhere dereferences one. */
#define Platform_IO struct PlatformWeb_IO

#else
#include "platform/platform_x_io.h"

#define Platform_IO_New PlatformX_IO_New
#define Platform_IO_Free PlatformX_IO_Free
#define Platform_IO_InitDat2Disk PlatformX_IO_InitDat2Disk
#define Platform_IO_InitDat1Disk PlatformX_IO_InitDat1Disk
#define Platform_IO_InitConfigPath PlatformX_IO_InitConfigPath
#define Platform_IO_InitScriptPath PlatformX_IO_InitScriptPath
#define Platform_IO_InitIoServer PlatformX_IO_InitIoServer
#define Platform_IO_InitCacheId PlatformX_IO_InitCacheId
#define Platform_IO_InitCacheRevision PlatformX_IO_InitCacheRevision
#define Platform_IO_LoadItem PlatformX_IO_LoadItem
#define Platform_IO_Process PlatformX_IO_Process
#define Platform_IO_Pump PlatformX_IO_Pump
#define Platform_IO_ServerReachable PlatformX_IO_ServerReachable
#define Platform_IO_MapKeyPut PlatformX_IO_MapKeyPut
#define Platform_IO_MapKeyPersist PlatformX_IO_MapKeyPersist
#define Platform_IO_SetWorkerThread PlatformX_IO_SetWorkerThread
#define Platform_IO_WorkerDecodeStats PlatformX_IO_WorkerDecodeStats
#define Platform_IO_BudgetWindow PlatformX_IO_BudgetWindow
#define Platform_IO_BudgetScope PlatformX_IO_BudgetScope
#define Platform_IO_Expedite PlatformX_IO_Expedite
#define Platform_IO_BudgetHeld PlatformX_IO_BudgetHeld
#define Platform_IO_BudgetStats PlatformX_IO_BudgetStats
#define Platform_IO_SetHoldFilter PlatformX_IO_SetHoldFilter
#define Platform_IO_SetFrameSource PlatformX_IO_SetFrameSource

#define Platform_IO struct PlatformX_IO

#endif

#endif
