/*
 * The content tree watched (torirs_maped_catalog.h, "External edits"): the
 * owner writes .rs2 and record files in their own text editor while the map
 * editor is open, and the editor shows it within a second, without a panel
 * having to ask.
 *
 * Compiled INTO torirs_maped.c (an #include at its end, after the catalog and
 * the links): the statics are that unit's.
 *
 *   Windows  ReadDirectoryChangesW on the content root with the subtree
 *            flag: one handle, a thread that waits on it and queues each
 *            changed path; an overflowed buffer asks for a sweep. The read
 *            is overlapped, so that the thread also waits for the stop and
 *            cancels its own read (CancelIo): cancelling another thread's
 *            blocked read is CancelSynchronousIo, which XP does not have,
 *            and this unit is in the client the XP lane builds.
 *   Linux    inotify, one watch per folder under the catalog's roots (folders
 *            made later are added as they appear); at the user's watch limit
 *            (fs.inotify.max_user_watches) it gives up, says so once, and the
 *            periodic sweep stays the only way an edit is seen.
 *   others   (macOS, the web) no watcher: said once; the periodic sweep.
 *
 * The service pass takes the queue once nothing has arrived for
 * MAPED_WATCH_DEBOUNCE_MS (an editor's save is several events: a temporary
 * file, a rename, a write, an attribute), and hands the paths to the
 * catalog (ToriRSMapEdCatalog_RefreshPathsIfChanged: a file whose size and
 * full-resolution mtime the index already holds -- the server's own save,
 * taken in by its RefreshPaths -- is left alone) and to the links (stale
 * only when a script, a spawn file or the world's source list differs from
 * what they hold). A folder made, removed or renamed, or a lost event, asks
 * for a whole sweep. Whatever changed what the catalog or the links answer
 * is broadcast as FACT_CATALOG_CHANGED to every window that asked for it.
 *
 * This server's own writes come back as events too, and are not changes made
 * outside the editor: the file host says each as it does it
 * (Editor_HostLocalOnTouch) -- a file written or removed, the temporary a
 * write goes through, a folder made or removed -- and so does a save made
 * another way (ToriRSMapEd_WatchOwnFile). An event for one of them is left
 * out while the file is as this server left it (the same size and
 * full-resolution mtime, or still gone; a temporary gone): an edit made after
 * it by another program changes that, and shows. A folder this server made
 * asks for no sweep: what is in it is listed and goes through the same test,
 * so another program's file put in it still shows. A folder's own "modified"
 * (a file made in it) names nothing itself and is left out. Each is
 * remembered for MAPED_WATCH_OWN_MS.
 */

#define MAPED_WATCH_DEBOUNCE_MS 60.0
#define MAPED_WATCH_MAX_QUEUE 4096
#define MAPED_WATCH_OWN_MS 30000.0
#define MAPED_WATCH_OWN_MAX 1024

/** A path this server wrote, removed or made (Editor_HostLocalOnTouch), and
 *  the state it left the path in. */
struct ToriRSMapEdWatchOwn
{
    char* rel;
    enum Editor_HostLocalTouch what;
    /** EDITOR_HOST_TOUCH_FILE: whether it was there after, and its stat. */
    int present;
    int64_t size;
    int64_t mtime_ns;
    double at_ms;
};

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <sys/inotify.h>
#define MAPED_WATCH_INOTIFY 1
#endif

struct ToriRSMapEdWatch
{
    char root[1024];
    /** The changed paths not yet taken (content-relative, '/'), and whether
     *  any event was lost or named a folder: then a whole sweep. */
    char** paths;
    /** Per path: every event for it was a change of contents (never a name
     *  made, removed or renamed). A folder's own "modified" (a file made in
     *  it, on NTFS) asks for no sweep: the file's event names the file. */
    unsigned char* modified_only;
    int count;
    int cap;
    int sweep;
    double last_event_ms;
    /** Paths the catalog takes in on the next service pass: its merge is
     *  the slow half, and a links question in between is answered first. */
    char** deferred;
    int deferred_count;
    /** This server's own writes (the service pass's thread only: the file
     *  host says them on the thread that saves). */
    struct ToriRSMapEdWatchOwn* own;
    int own_count;
    int own_cap;
#if defined(_WIN32)
    HANDLE dir;
    HANDLE thread;
    CRITICAL_SECTION lock;
    /** Set once, by the stop: the thread waits for it beside its read. */
    HANDLE stop;
    /** The read's own event (OVERLAPPED::hEvent). */
    HANDLE read_done;
#elif defined(MAPED_WATCH_INOTIFY)
    int fd;
    int* wds;
    char** wd_rels;
    int wd_count;
    int wd_cap;
#endif
};

static void
watch_queue(
    struct ToriRSMapEdWatch* watch,
    const char* rel,
    int modified)
{
    for( int i = 0; i < watch->count; i++ )
        if( strcmp(watch->paths[i], rel) == 0 )
        {
            if( !modified )
                watch->modified_only[i] = 0;
            goto stamped;
        }
    if( watch->count >= MAPED_WATCH_MAX_QUEUE )
    {
        watch->sweep = 1;
        goto stamped;
    }
    if( watch->count == watch->cap )
    {
        int const cap = watch->cap ? watch->cap * 2 : 64;
        watch->paths = ToriMem_Realloc(ToriMem_Editor(), watch->paths, (size_t)cap * sizeof(*watch->paths));
        watch->modified_only = ToriMem_Realloc(ToriMem_Editor(), watch->modified_only, (size_t)cap);
        assert(watch->paths);
        assert(watch->modified_only);
        watch->cap = cap;
    }
    watch->paths[watch->count] = ToriMem_Strdup(ToriMem_Editor(), rel);
    assert(watch->paths[watch->count]);
    watch->modified_only[watch->count] = modified ? 1 : 0;
    watch->count++;
stamped:
    watch->last_event_ms = cat_now_ms();
}

/* ---- Windows: ReadDirectoryChangesW --------------------------------------- */

#if defined(_WIN32)
static unsigned __stdcall
watch_thread_main(void* arg)
{
    struct ToriRSMapEdWatch* watch = arg;
    /* DWORD-aligned, as the call requires. */
    static DWORD buffer[64 * 1024 / sizeof(DWORD)];
    for( ;; )
    {
        HANDLE const waits[2] = { watch->stop, watch->read_done };
        OVERLAPPED io;
        DWORD got = 0;
        BOOL ok;

        memset(&io, 0, sizeof(io));
        io.hEvent = watch->read_done;
        ok = ReadDirectoryChangesW(watch->dir, buffer, sizeof(buffer), TRUE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE
                | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_CREATION,
            NULL, &io, NULL);
        if( ok )
        {
            if( WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0 )
            {
                /* `io` and `buffer` are the read's until it has ended. */
                (void)CancelIo(watch->dir);
                (void)GetOverlappedResult(watch->dir, &io, &got, TRUE);
                break;
            }
            ok = GetOverlappedResult(watch->dir, &io, &got, FALSE);
        }
        else if( WaitForSingleObject(watch->stop, 0) == WAIT_OBJECT_0 )
            break;
        EnterCriticalSection(&watch->lock);
        if( !ok || got == 0 )
        {
            /* The buffer overflowed (or the call failed): events were lost. */
            watch->sweep = 1;
            watch->last_event_ms = cat_now_ms();
        }
        else
        {
            const unsigned char* at = (const unsigned char*)buffer;
            for( ;; )
            {
                const FILE_NOTIFY_INFORMATION* info = (const FILE_NOTIFY_INFORMATION*)at;
                char rel[1024];
                int const n = WideCharToMultiByte(CP_UTF8, 0, info->FileName, (int)(info->FileNameLength / 2), rel,
                    (int)sizeof(rel) - 1, NULL, NULL);
                if( n > 0 )
                {
                    rel[n] = '\0';
                    for( char* c = rel; *c; c++ )
                        if( *c == '\\' )
                            *c = '/';
                    watch_queue(watch, rel, info->Action == FILE_ACTION_MODIFIED);
                }
                if( info->NextEntryOffset == 0 )
                    break;
                at += info->NextEntryOffset;
            }
        }
        LeaveCriticalSection(&watch->lock);
        if( !ok )
            Sleep(200);
    }
    ToriMem_ThreadExit();
    return 0;
}
#endif

/* ---- Linux: inotify ---------------------------------------------------------- */

#if defined(MAPED_WATCH_INOTIFY)
/** Watch `rel` (content-relative folder, "" the root) and every folder
 *  below it whose name does not start with '.'. 0 at the watch limit. */
static int
watch_add_tree(
    struct ToriRSMapEdWatch* watch,
    const char* rel)
{
    char path[2100];
    struct TRDirList dir;
    struct TRDirEntry entry;
    int wd;

    snprintf(path, sizeof(path), "%s%s%s", watch->root, rel[0] ? "/" : "", rel);
    wd = inotify_add_watch(watch->fd, path,
        IN_CLOSE_WRITE | IN_MOVED_FROM | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_DELETE_SELF | IN_ATTRIB);
    if( wd < 0 )
        return errno != ENOSPC && errno != ENOMEM;
    if( watch->wd_count == watch->wd_cap )
    {
        int const cap = watch->wd_cap ? watch->wd_cap * 2 : 1024;
        watch->wds = ToriMem_Realloc(ToriMem_Editor(), watch->wds, (size_t)cap * sizeof(*watch->wds));
        watch->wd_rels = ToriMem_Realloc(ToriMem_Editor(), watch->wd_rels, (size_t)cap * sizeof(*watch->wd_rels));
        assert(watch->wds);
        assert(watch->wd_rels);
        watch->wd_cap = cap;
    }
    watch->wds[watch->wd_count] = wd;
    watch->wd_rels[watch->wd_count] = ToriMem_Strdup(ToriMem_Editor(), rel);
    assert(watch->wd_rels[watch->wd_count]);
    watch->wd_count++;
    if( !TRDir_Open(&dir, path) )
        return 1;
    while( TRDir_Next(&dir, &entry) )
    {
        char below[1100];
        int is_dir = entry.is_dir;
        if( entry.name[0] == '.' )
            continue;
        snprintf(below, sizeof(below), "%s%s%s", rel, rel[0] ? "/" : "", entry.name);
        if( is_dir < 0 )
        {
            char full[2200];
            int64_t size;
            int64_t mtime;
            snprintf(full, sizeof(full), "%s/%s", watch->root, below);
            if( !TRDir_Stat(full, &size, &mtime, &is_dir) )
                continue;
        }
        if( is_dir && !watch_add_tree(watch, below) )
        {
            TRDir_Close(&dir);
            return 0;
        }
    }
    TRDir_Close(&dir);
    return 1;
}

static const char*
watch_wd_rel(
    const struct ToriRSMapEdWatch* watch,
    int wd)
{
    for( int i = 0; i < watch->wd_count; i++ )
        if( watch->wds[i] == wd )
            return watch->wd_rels[i];
    return NULL;
}

/** Read what inotify has queued, without blocking. */
static void
watch_inotify_drain(struct ToriRSMapEdWatch* watch)
{
    char buffer[16384] __attribute__((aligned(__alignof__(struct inotify_event))));
    for( ;; )
    {
        ssize_t const got = read(watch->fd, buffer, sizeof(buffer));
        if( got <= 0 )
            return;
        for( char* at = buffer; at < buffer + got; )
        {
            const struct inotify_event* event = (const struct inotify_event*)at;
            const char* dir = watch_wd_rel(watch, event->wd);
            at += sizeof(*event) + event->len;
            if( event->mask & IN_Q_OVERFLOW )
            {
                watch->sweep = 1;
                watch->last_event_ms = cat_now_ms();
                continue;
            }
            if( !dir || event->len == 0 || event->name[0] == '.' )
                continue;
            {
                char rel[1100];
                snprintf(rel, sizeof(rel), "%s%s%s", dir, dir[0] ? "/" : "", event->name);
                if( (event->mask & IN_ISDIR) && (event->mask & (IN_CREATE | IN_MOVED_TO)) )
                    (void)watch_add_tree(watch, rel);
                watch_queue(watch, rel, (event->mask & (IN_CLOSE_WRITE | IN_ATTRIB)) && !(event->mask & IN_ISDIR));
            }
        }
    }
}
#endif

/* ---- this server's own writes ------------------------------------------------ */

static void
watch_own_note(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdWatch* watch,
    const char* rel,
    enum Editor_HostLocalTouch what)
{
    struct ToriRSMapEdWatchOwn* own = NULL;
    double const now = cat_now_ms();

    for( int i = 0; i < watch->own_count && !own; i++ )
        if( strcmp(watch->own[i].rel, rel) == 0 )
            own = &watch->own[i];
    if( !own )
    {
        if( watch->own_count == MAPED_WATCH_OWN_MAX )
        {
            /* The oldest goes: its events have long been taken. */
            int oldest = 0;
            for( int i = 1; i < watch->own_count; i++ )
                if( watch->own[i].at_ms < watch->own[oldest].at_ms )
                    oldest = i;
            ToriMem_Free(ToriMem_Editor(), watch->own[oldest].rel);
            watch->own[oldest] = watch->own[--watch->own_count];
        }
        if( watch->own_count == watch->own_cap )
        {
            int const cap = watch->own_cap ? watch->own_cap * 2 : 32;
            watch->own = ToriMem_Realloc(ToriMem_Editor(), watch->own, (size_t)cap * sizeof(*watch->own));
            assert(watch->own);
            watch->own_cap = cap;
        }
        own = &watch->own[watch->own_count++];
        memset(own, 0, sizeof(*own));
        own->rel = ToriMem_Strdup(ToriMem_Editor(), rel);
        assert(own->rel);
    }
    own->what = what;
    own->at_ms = now;
    own->present = 0;
    own->size = -1;
    own->mtime_ns = -1;
    if( what == EDITOR_HOST_TOUCH_FILE )
    {
        char full[2200];
        int is_dir = 0;
        snprintf(full, sizeof(full), "%s/%s", maped->content_dir, rel);
        own->present = TRDir_Stat(full, &own->size, &own->mtime_ns, &is_dir);
    }
}

/** Editor_HostLocalOnTouch's listener: `user` is the server. */
static void
watch_own_touch(
    void* user,
    const char* rel,
    enum Editor_HostLocalTouch what)
{
    struct ToriRSMapEd* maped = user;
    assert(maped);
    if( maped->watch )
        watch_own_note(maped, maped->watch, rel, what);
}

void
ToriRSMapEd_WatchOwnFile(
    struct ToriRSMapEd* maped,
    const char* rel)
{
    assert(maped);
    assert(rel);
    if( maped->watch )
        watch_own_note(maped, maped->watch, rel, EDITOR_HOST_TOUCH_FILE);
}

static void
watch_own_expire(struct ToriRSMapEdWatch* watch)
{
    double const now = cat_now_ms();
    for( int i = 0; i < watch->own_count; )
    {
        if( now - watch->own[i].at_ms < MAPED_WATCH_OWN_MS )
        {
            i++;
            continue;
        }
        ToriMem_Free(ToriMem_Editor(), watch->own[i].rel);
        watch->own[i] = watch->own[--watch->own_count];
    }
}

/**
 * Whether the event for `rel` is this server's own and is left out:
 *   0  not ours (or no longer as we left it): a change made outside;
 *   1  ours, or a folder's own "modified": left out;
 *   2  a folder this server made, there now: left out, and what is in it is
 *      for the caller to list (no sweep).
 * `exists`, `is_dir`, `size` and `mtime_ns` are the path's stat now.
 */
static int
watch_own_event(
    struct ToriRSMapEdWatch* watch,
    const char* rel,
    int modified,
    int exists,
    int is_dir,
    int64_t size,
    int64_t mtime_ns)
{
    if( exists && is_dir && modified )
        return 1;
    for( int i = 0; i < watch->own_count; i++ )
    {
        struct ToriRSMapEdWatchOwn* own = &watch->own[i];
        if( strcmp(own->rel, rel) != 0 )
            continue;
        if( own->what == EDITOR_HOST_TOUCH_FOLDER )
            return exists && is_dir ? 2 : exists ? 0 : 1;
        if( own->what == EDITOR_HOST_TOUCH_TEMP )
            return exists ? 0 : 1;
        if( exists == own->present && (!exists || (!is_dir && size == own->size && mtime_ns == own->mtime_ns)) )
            return 1;
        /* Changed since: another program's edit. Forgotten, so a later
         * event for it is judged as anyone's. */
        ToriMem_Free(ToriMem_Editor(), own->rel);
        watch->own[i] = watch->own[--watch->own_count];
        return 0;
    }
    return 0;
}

/** Append `rel` to a taken batch (once; a NULL slot is one already left
 *  out). */
static void
watch_batch_add(
    char*** paths,
    unsigned char** modified_only,
    int* count,
    int* cap,
    const char* rel)
{
    for( int i = 0; i < *count; i++ )
        if( (*paths)[i] && strcmp((*paths)[i], rel) == 0 )
            return;
    if( *count == *cap )
    {
        int const grown = *cap ? *cap * 2 : 64;
        *paths = ToriMem_Realloc(ToriMem_Editor(), *paths, (size_t)grown * sizeof(**paths));
        *modified_only = ToriMem_Realloc(ToriMem_Editor(), *modified_only, (size_t)grown);
        assert(*paths);
        assert(*modified_only);
        *cap = grown;
    }
    (*paths)[*count] = ToriMem_Strdup(ToriMem_Editor(), rel);
    assert((*paths)[*count]);
    (*modified_only)[*count] = 0;
    (*count)++;
}

/** Every file and folder under `rel` (a folder this server made), appended
 *  to the batch to be judged like any event. 0 when there were more than
 *  the queue holds (then a sweep). */
static int
watch_batch_list(
    struct ToriRSMapEd* maped,
    const char* rel,
    char*** paths,
    unsigned char** modified_only,
    int* count,
    int* cap)
{
    char full[2200];
    struct TRDirList dir;
    struct TRDirEntry entry;
    int ok = 1;

    snprintf(full, sizeof(full), "%s/%s", maped->content_dir, rel);
    if( !TRDir_Open(&dir, full) )
        return 1;
    while( ok && TRDir_Next(&dir, &entry) )
    {
        char below[1100];
        if( entry.name[0] == '.' )
            continue;
        if( *count >= MAPED_WATCH_MAX_QUEUE )
        {
            ok = 0;
            break;
        }
        snprintf(below, sizeof(below), "%s/%s", rel, entry.name);
        /* A folder below is judged when its turn comes: ours too, or not. */
        watch_batch_add(paths, modified_only, count, cap, below);
    }
    TRDir_Close(&dir);
    return ok;
}

/* ---- the server's side ------------------------------------------------------- */

void
ToriRSMapEd_WatchStart(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdWatch* watch;
    double const t0 = cat_now_ms();

    assert(maped);
    assert(!maped->watch);
    if( getenv("TORIRSMAPED_NO_WATCH") && getenv("TORIRSMAPED_NO_WATCH")[0] == '1' )
    {
        TORIRS_REPORT("torirsmaped: watch: off (TORIRSMAPED_NO_WATCH=1): an edit made outside the editor shows at "
                      "the next sweep\n");
        return;
    }
    watch = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*watch));
    assert(watch);
    snprintf(watch->root, sizeof(watch->root), "%s", maped->content_dir);
#if defined(_WIN32)
    watch->dir = CreateFileA(watch->root, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    if( watch->dir == INVALID_HANDLE_VALUE )
    {
        TORIRS_REPORT("torirsmaped: watch: cannot watch %s (error %lu): an edit made outside the editor shows at the "
                      "next sweep\n",
            watch->root, (unsigned long)GetLastError());
        ToriMem_Free(ToriMem_Editor(), watch);
        return;
    }
    InitializeCriticalSection(&watch->lock);
    /* Manual reset both: the stop stays said, and a read resets its own. */
    watch->stop = CreateEventA(NULL, TRUE, FALSE, NULL);
    watch->read_done = CreateEventA(NULL, TRUE, FALSE, NULL);
    assert(watch->stop);
    assert(watch->read_done);
    {
        uintptr_t const handle = _beginthreadex(NULL, 0, watch_thread_main, watch, 0, NULL);
        if( handle == 0 )
        {
            TORIRS_REPORT("torirsmaped: watch: no thread to watch %s: the periodic sweep only\n", watch->root);
            CloseHandle(watch->dir);
            CloseHandle(watch->stop);
            CloseHandle(watch->read_done);
            DeleteCriticalSection(&watch->lock);
            ToriMem_Free(ToriMem_Editor(), watch);
            return;
        }
        watch->thread = (HANDLE)handle;
    }
    TORIRS_REPORT("torirsmaped: watch: watching %s (ReadDirectoryChangesW, the whole tree)\n", watch->root);
#elif defined(MAPED_WATCH_INOTIFY)
    watch->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if( watch->fd < 0 )
    {
        TORIRS_REPORT("torirsmaped: watch: no inotify (%s): an edit made outside the editor shows at the next "
                      "sweep\n",
            strerror(errno));
        ToriMem_Free(ToriMem_Editor(), watch);
        return;
    }
    if( !watch_add_tree(watch, "") )
    {
        TORIRS_REPORT("torirsmaped: watch: the inotify watch limit was reached after %d folders "
                      "(fs.inotify.max_user_watches): not watching; an edit made outside the editor shows at the "
                      "next sweep\n",
            watch->wd_count);
        close(watch->fd);
        for( int i = 0; i < watch->wd_count; i++ )
            ToriMem_Free(ToriMem_Editor(), watch->wd_rels[i]);
        ToriMem_Free(ToriMem_Editor(), watch->wds);
        ToriMem_Free(ToriMem_Editor(), watch->wd_rels);
        ToriMem_Free(ToriMem_Editor(), watch);
        return;
    }
    TORIRS_REPORT("torirsmaped: watch: watching %s (inotify, %d folders, %.0f ms)\n", watch->root, watch->wd_count,
        cat_now_ms() - t0);
#else
    TORIRS_REPORT("torirsmaped: watch: no file watcher on this platform: an edit made outside the editor shows at "
                  "the next sweep\n");
    ToriMem_Free(ToriMem_Editor(), watch);
    return;
#endif
    (void)t0;
    maped->watch = watch;
    /* What the file host writes is this server's own (watch_own_event). */
    Editor_HostLocalOnTouch(&maped->files, watch_own_touch, maped);
}

void
ToriRSMapEd_WatchStop(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdWatch* watch;
    assert(maped);
    watch = maped->watch;
    if( !watch )
        return;
    maped->watch = NULL;
    /* Closed first at the server's close: then nobody is left to say. */
    if( maped->files.vtable )
        Editor_HostLocalOnTouch(&maped->files, NULL, NULL);
#if defined(_WIN32)
    SetEvent(watch->stop);
    WaitForSingleObject(watch->thread, INFINITE);
    CloseHandle(watch->thread);
    CloseHandle(watch->dir);
    CloseHandle(watch->stop);
    CloseHandle(watch->read_done);
    DeleteCriticalSection(&watch->lock);
#elif defined(MAPED_WATCH_INOTIFY)
    close(watch->fd);
    for( int i = 0; i < watch->wd_count; i++ )
        ToriMem_Free(ToriMem_Editor(), watch->wd_rels[i]);
    ToriMem_Free(ToriMem_Editor(), watch->wds);
    ToriMem_Free(ToriMem_Editor(), watch->wd_rels);
#endif
    for( int i = 0; i < watch->count; i++ )
        ToriMem_Free(ToriMem_Editor(), watch->paths[i]);
    ToriMem_Free(ToriMem_Editor(), watch->paths);
    ToriMem_Free(ToriMem_Editor(), watch->modified_only);
    for( int i = 0; i < watch->deferred_count; i++ )
        ToriMem_Free(ToriMem_Editor(), watch->deferred[i]);
    ToriMem_Free(ToriMem_Editor(), watch->deferred);
    for( int i = 0; i < watch->own_count; i++ )
        ToriMem_Free(ToriMem_Editor(), watch->own[i].rel);
    ToriMem_Free(ToriMem_Editor(), watch->own);
    ToriMem_Free(ToriMem_Editor(), watch);
}

/** Whether `rel` is one the links read and it differs from what they hold. */
static int
watch_links_path_changed(
    struct ToriRSMapEd* maped,
    const char* rel)
{
    const struct ToriRSMapEdLinksState* state = &maped->links_state;
    size_t const n = strlen(rel);
    char full[2200];
    int64_t size = -1;
    int64_t mtime = -1;
    int is_dir = 0;
    char* const* found;

    if( strncmp(rel, "pack/", 5) == 0
        && (strstr(rel, "/script.packsources") || strstr(rel, "/spawn.packsources") || strstr(rel, "/pack_revconfig_")) )
        return 1;
    if( !(n > 4 && strcmp(rel + n - 4, ".rs2") == 0) && !(n > 6 && strcmp(rel + n - 6, ".spawn") == 0) )
        return 0;
    if( !maped->links_loaded )
        return 1;
    snprintf(full, sizeof(full), "%s/%s", maped->content_dir, rel);
    if( !TRDir_Stat(full, &size, &mtime, &is_dir) )
        return 1; /* gone */
    if( n > 6 && strcmp(rel + n - 6, ".spawn") == 0 )
        return 1;
    found = state->set.file_count > 0
                ? bsearch(&rel, state->set.files, (size_t)state->set.file_count, sizeof(*state->set.files), links_cmp)
                : NULL;
    if( !found )
        return 0; /* in no revconfig until its list names it: the list's change brings it */
    {
        const struct ToriRSMapEdLinksFile* file = &state->files[found - state->set.files];
        return file->size != size || file->mtime_ns != mtime;
    }
}

/** The undo history names `text` with a TEXT_SPLICE: its offsets are into
 *  the text as the editor holds it, so reading the file again under it would
 *  make an Undo splice the wrong bytes. */
static int
watch_doc_spliced(
    const struct ToriRSMapEd* maped,
    const struct Editor_TextDoc* text)
{
    for( int i = 0; i < maped->undo.count; i++ )
    {
        const struct Editor_Cmd* command = &maped->undo.commands[i];
        if( command->kind == EDITOR_CMD_TEXT_SPLICE && command->doc_kind == text->kind
            && strcmp(command->doc_key, text->key) == 0 )
            return 1;
    }
    return 0;
}

/**
 * The documents the editor holds whose file changed outside it, appended to
 * FACT_CATALOG_CHANGED as `u32 n, n x (u32 kind, string key, u32 state,
 * string disk)`:
 *   state 0  read again here (it had no unsaved edits): a window re-opens it
 *            and shows the file; `disk` is "".
 *   state 1  it holds unsaved edits: kept; `disk` is the file's text (its
 *            record block), so the window can offer Reload as an edit of its
 *            own (one undo step) or Keep mine.
 *   state 2  saved, but the undo history splices it: kept, as state 1.
 * Each text document (scripts, record blocks, lists) is read through the
 * host as an open would read it and compared, so a record block is matched
 * however its world resolves it. A changed map square is not a text: left.
 */
static int
watch_docs_changed(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdBuf* out)
{
    struct ToriRSMapEdBuf rows;
    int n = 0;

    memset(&rows, 0, sizeof(rows));
    for( int i = 0; i < maped->doc.text_count; i++ )
    {
        struct Editor_TextDoc* text = maped->doc.texts[i];
        struct EditorHost_Blob blob = { NULL, 0 };
        enum EditorHost_Status status;
        uint32_t state;

        if( !text->loaded || (text->kind != EDITOR_DOC_TEXT && text->kind != EDITOR_DOC_CFG) )
            continue;
        /* The scripted spawns list is made from the scripts, not a file. */
        if( strncmp(text->key, "spawns:", 7) == 0 )
            continue;
        status = maped->files.vtable->doc_load(maped->files.user_data, text->kind, text->key, 0, &blob);
        if( status == EDITOR_HOST_ABSENT )
            status = EDITOR_HOST_OK;
        if( status != EDITOR_HOST_OK
            || (blob.size == text->length && (blob.size == 0 || memcmp(blob.data, text->text, blob.size) == 0)) )
        {
            Editor_HostBlobFree(&blob);
            continue;
        }
        state = text->dirty ? 1u : watch_doc_spliced(maped, text) ? 2u : 0u;
        ToriRSMapEd_PutU32(&rows, (uint32_t)text->kind);
        ToriRSMapEd_PutString(&rows, text->key);
        ToriRSMapEd_PutU32(&rows, state);
        if( state == 0 )
        {
            Editor_TextDocSet(text, blob.data ? blob.data : "", blob.size);
            ToriRSMapEd_PutString(&rows, "");
            TORIRS_REPORT("torirsmaped: watch: %s changed outside the editor: read again\n", text->key);
        }
        else
        {
            /* The block as the file has it now; one past the wire's frame
             * bound is left out (the window then offers Keep mine only). */
            char* disk = ToriMem_Alloc(ToriMem_Editor(), blob.size + 1);
            assert(disk);
            if( blob.size > 0 )
                memcpy(disk, blob.data, blob.size);
            disk[blob.size] = '\0';
            ToriRSMapEd_PutString(&rows, blob.size < 512 * 1024 ? disk : "");
            ToriMem_Free(ToriMem_Editor(), disk);
            TORIRS_REPORT("torirsmaped: watch: %s changed outside the editor while it %s: kept\n", text->key,
                state == 1 ? "holds unsaved edits" : "is in the undo history");
        }
        Editor_HostBlobFree(&blob);
        n++;
    }
    ToriRSMapEd_PutU32(out, (uint32_t)n);
    if( n > 0 )
        ToriRSMapEd_BufWrite(out, ToriRSMapEd_BufPeek(&rows), (int)ToriRSMapEd_BufAvailable(&rows));
    ToriRSMapEd_BufFree(&rows);
    return n;
}

/** FACT_CATALOG_CHANGED to every window that asked for it (a CATALOG_QUERY
 *  with TORIRSMAPED_CATALOG_WATCH). `docs` is watch_docs_changed's tail
 *  (NULL: none). */
static void
watch_broadcast(
    struct ToriRSMapEd* maped,
    char* const* paths,
    int count,
    const struct ToriRSMapEdBuf* docs)
{
    struct ToriRSMapEdBuf out;
    int sent = 0;
    memset(&out, 0, sizeof(out));
    ToriRSMapEd_PutU32(&out, ToriRSMapEdCatalog_Revision(maped->catalog));
    ToriRSMapEd_PutU32(&out, maped->links_revision);
    ToriRSMapEd_PutU32(&out, (uint32_t)count);
    for( int i = 0; i < count; i++ )
        ToriRSMapEd_PutString(&out, paths[i]);
    if( docs )
        ToriRSMapEd_BufWrite(&out, ToriRSMapEd_BufPeek(docs), (int)ToriRSMapEd_BufAvailable(docs));
    else
        ToriRSMapEd_PutU32(&out, 0);
    for( int i = 0; i < TORIRSMAPED_SESSION_MAX; i++ )
    {
        struct ToriRSMapEdSession* session = maped->sessions[i];
        if( !session || !session->alive || !session->catalog_changed )
            continue;
        send_buf(session, TORIRSMAPED_FACT_CATALOG_CHANGED, &out);
        sent++;
    }
    ToriRSMapEd_BufFree(&out);
    (void)sent;
}

void
ToriRSMapEd_WatchService(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdWatch* watch = maped->watch;
    char** paths = NULL;
    unsigned char* modified_only = NULL;
    int count = 0;
    int cap = 0;
    int sweep = 0;
    /* What the catalog took in on this pass (named to the windows: a record
     * file edited outside the editor reaches no links, but the window says
     * which file it was), and the documents that changed under the editor. */
    char** taken = NULL;
    int taken_count = 0;
    struct ToriRSMapEdBuf docs;
    int doc_count = 0;

    assert(maped);
    memset(&docs, 0, sizeof(docs));
    /* Last pass's paths, to the catalog (only those whose size or mtime it
     * does not already hold: its own saves were taken in by RefreshPaths). */
    if( watch && watch->deferred_count > 0 && maped->catalog && ToriRSMapEdCatalog_Built(maped->catalog) )
    {
        double const t0 = cat_now_ms();
        uint32_t const maps = ToriRSMapEdCatalog_MapsRevision(maped->catalog);
        int const changed = ToriRSMapEdCatalog_RefreshPathsIfChanged(
            maped->catalog, (const char* const*)watch->deferred, watch->deferred_count);
        if( ToriRSMapEdCatalog_MapsRevision(maped->catalog) != maps )
            catalog_atlas_changed(maped, 0);
        if( changed )
            TORIRS_REPORT("torirsmaped: watch: catalog took in %d file(s) changed outside the editor (%.0f ms)\n",
                watch->deferred_count, cat_now_ms() - t0);
        if( changed )
        {
            taken = watch->deferred;
            taken_count = watch->deferred_count;
        }
        else
        {
            for( int i = 0; i < watch->deferred_count; i++ )
                ToriMem_Free(ToriMem_Editor(), watch->deferred[i]);
            ToriMem_Free(ToriMem_Editor(), watch->deferred);
        }
        watch->deferred = NULL;
        watch->deferred_count = 0;
    }
    if( watch && maped->catalog )
    {
#if defined(MAPED_WATCH_INOTIFY)
        watch_inotify_drain(watch);
#endif
#if defined(_WIN32)
        EnterCriticalSection(&watch->lock);
#endif
        if( (watch->count > 0 || watch->sweep) && cat_now_ms() - watch->last_event_ms >= MAPED_WATCH_DEBOUNCE_MS )
        {
            paths = watch->paths;
            modified_only = watch->modified_only;
            count = watch->count;
            cap = watch->cap;
            sweep = watch->sweep;
            watch->paths = NULL;
            watch->modified_only = NULL;
            watch->count = 0;
            watch->cap = 0;
            watch->sweep = 0;
        }
#if defined(_WIN32)
        LeaveCriticalSection(&watch->lock);
#endif
    }
    /* This server's own writes are left out (watch_own_event); a folder it
     * made has what is in it judged the same way, in place of a sweep. A
     * path appended here is judged when the loop reaches it. */
    if( watch )
    {
        int kept = 0;
        watch_own_expire(watch);
        for( int i = 0; i < count; i++ )
        {
            char full[2200];
            int64_t size = -1;
            int64_t mtime = -1;
            int is_dir = 0;
            int verdict;
            snprintf(full, sizeof(full), "%s/%s", maped->content_dir, paths[i]);
            int const exists = TRDir_Stat(full, &size, &mtime, &is_dir);
            verdict = watch_own_event(watch, paths[i], modified_only[i], exists, is_dir, size, mtime);
            if( verdict == 2 && !watch_batch_list(maped, paths[i], &paths, &modified_only, &count, &cap) )
                sweep = 1;
            if( verdict != 0 )
            {
                maped->watch_own_events++;
                ToriMem_Free(ToriMem_Editor(), paths[i]);
                paths[i] = NULL;
            }
        }
        for( int i = 0; i < count; i++ )
        {
            if( !paths[i] )
                continue;
            paths[kept] = paths[i];
            modified_only[kept] = modified_only[i];
            kept++;
        }
        count = kept;
    }
    if( count > 0 || sweep )
    {
        double const t0 = cat_now_ms();
        int links = 0;
        int changed = 0;
        int kept = 0;
        /* A folder (made, gone, renamed) cannot be named to RefreshPaths:
         * its files are found by a sweep. */
        for( int i = 0; i < count; i++ )
        {
            char full[2200];
            int64_t size;
            int64_t mtime;
            int is_dir = 0;
            const char* base = strrchr(paths[i], '/');
            snprintf(full, sizeof(full), "%s/%s", maped->content_dir, paths[i]);
            int const exists = TRDir_Stat(full, &size, &mtime, &is_dir);
            if( exists ? is_dir && !modified_only[i] : !strchr(base ? base : paths[i], '.') )
                sweep = 1;
            /* A file the watcher named is in the next Submit's changed set
             * (the server's own saves too: noted twice is once). A folder is
             * named by its files' events, or by the sweep above. */
            if( maped->changes && !(exists && is_dir) )
                ToriRSMapEdChangeSet_Note(maped->changes, paths[i]);
            if( watch_links_path_changed(maped, paths[i]) )
                links = 1;
        }
        /* A folder made, removed or renamed, or a lost event: its files were
         * not named, so the next build catches up rather than miss one. */
        if( sweep && maped->changes )
            ToriRSMapEdChangeSet_Lost(maped->changes);
        if( sweep )
        {
            ToriRSMapEdCatalog_Revalidate(maped->catalog);
            links = 1;
        }
        /* The documents the editor holds, before anything is answered from
         * them again. */
        doc_count = watch_docs_changed(maped, &docs);
        if( links && !sweep && maped->links_loaded && !maped->links_job && !maped->links_stale )
        {
            /* Scripts and spawn files the links hold, edited: read just
             * those, no walk. A file made or gone needs the walk. */
            int const r = ToriRSMapEd_LinksStateUpdateFiles(maped->content_dir, &maped->links_state,
                (const char* const*)paths, count);
            if( r >= 0 )
            {
                if( r > 0 )
                {
                    maped->links_revision++;
                    if( maped->links_path[0] )
                    {
                        char why[512];
                        if( !ToriRSMapEd_LinksStateSave(&maped->links_state, maped->content_dir, maped->links_path,
                                why, sizeof(why)) )
                            TORIRS_ERR("torirsmaped: links: could not save %s: %s\n", maped->links_path, why);
                    }
                }
                links = r > 0 ? 2 : 0;
            }
        }
        /* The catalog on the next pass: its merge is the slow half (~0.2-0.6
         * s on the owner's tree), and a links question asked meanwhile is
         * answered first. */
        if( count > 0 && watch )
        {
            watch->deferred = ToriMem_Realloc(ToriMem_Editor(), watch->deferred,
                (size_t)(watch->deferred_count + count) * sizeof(*watch->deferred));
            assert(watch->deferred);
            for( int i = 0; i < count; i++ )
            {
                watch->deferred[watch->deferred_count] = ToriMem_Strdup(ToriMem_Editor(), paths[i]);
                assert(watch->deferred[watch->deferred_count]);
                watch->deferred_count++;
            }
        }
        if( links == 1 )
        {
            maped->links_stale = 1;
            maped->links_stale_serial++;
        }
        /* Only the paths that changed something go out (the server's own
         * writes come back as events too, and change nothing). */
        for( int i = 0; i < count; i++ )
        {
            if( links )
                paths[kept++] = paths[i];
            else
                ToriMem_Free(ToriMem_Editor(), paths[i]);
        }
        count = kept;
        if( links || sweep )
            TORIRS_REPORT("torirsmaped: watch: %d script/spawn file(s) changed outside the editor%s%s (%.0f ms)\n",
                count, links == 1 ? ": links rebuilding" : links == 2 ? ": links updated" : "",
                sweep ? "; sweeping the tree" : "", cat_now_ms() - t0);
        (void)changed;
    }
    /* The links follow (a rebuild after an edit, a validation's end). */
    ToriRSMapEd_LinksService(maped);
    /* The record files the catalog took in, named too (once each). */
    for( int t = 0; t < taken_count; t++ )
    {
        int seen = 0;
        for( int i = 0; i < count && !seen; i++ )
            seen = strcmp(paths[i], taken[t]) == 0;
        if( seen )
        {
            ToriMem_Free(ToriMem_Editor(), taken[t]);
            continue;
        }
        paths = ToriMem_Realloc(ToriMem_Editor(), paths, (size_t)(count + 1) * sizeof(*paths));
        assert(paths);
        paths[count++] = taken[t];
    }
    ToriMem_Free(ToriMem_Editor(), taken);
    /* What the catalog or the links answer moved (an edit taken in, a
     * validation that found one, a save): the windows that asked hear it. */
    if( maped->catalog && ToriRSMapEdCatalog_Built(maped->catalog) )
    {
        uint32_t const catalog_revision = ToriRSMapEdCatalog_Revision(maped->catalog);
        if( catalog_revision != maped->watch_catalog_revision || maped->links_revision != maped->watch_links_revision
            || count > 0 || doc_count > 0 )
        {
            int const first = maped->watch_catalog_revision == 0 && maped->watch_links_revision == 0;
            maped->watch_catalog_revision = catalog_revision;
            maped->watch_links_revision = maped->links_revision;
            if( !first || count > 0 || doc_count > 0 )
            {
                watch_broadcast(maped, paths, count, doc_count > 0 ? &docs : NULL);
                maped->watch_named_paths += count;
            }
        }
    }
    ToriRSMapEd_BufFree(&docs);
    for( int i = 0; i < count; i++ )
        ToriMem_Free(ToriMem_Editor(), paths[i]);
    ToriMem_Free(ToriMem_Editor(), paths);
    ToriMem_Free(ToriMem_Editor(), modified_only);
}

/**
 * Before a Submit takes the changed set: every event the watcher holds, also
 * those still in their debounce, is noted now (they stay queued for the
 * catalog and the links as before). A program that saved a file and then
 * asked for a Submit (the debugger's launch after VS Code saved its buffers)
 * may be a few milliseconds ahead of the thread that hears it on Windows: a
 * short wait while events keep arriving covers that. No watcher (the
 * platform has none, or the inotify limit was reached): the build catches up,
 * since nothing else would see an edit made outside the editor.
 */
static void
ToriRSMapEd_WatchNoteChanges(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdWatch* watch = maped->watch;

    if( !maped->changes )
        return;
    if( !watch )
    {
        ToriRSMapEdChangeSet_Lost(maped->changes);
        return;
    }
#if defined(MAPED_WATCH_INOTIFY)
    watch_inotify_drain(watch);
#endif
#if defined(_WIN32)
    {
        double const t0 = cat_now_ms();
        /* At most 50 ms, and only while the last event is that recent. */
        while( cat_now_ms() - t0 < 50.0 )
        {
            double last;
            EnterCriticalSection(&watch->lock);
            last = watch->last_event_ms;
            LeaveCriticalSection(&watch->lock);
            if( last <= 0 || cat_now_ms() - last >= 20.0 )
                break;
            Sleep(5);
        }
    }
    EnterCriticalSection(&watch->lock);
#endif
    /* Folders among them are left to the service pass (it sweeps); this
     * server's own writes are in the set already (saved_path_add), and its
     * temporaries are no change. */
    for( int i = 0; i < watch->count; i++ )
    {
        char full[2200];
        int64_t size = -1;
        int64_t mtime = -1;
        int is_dir = 0;
        int exists;
        if( !watch->modified_only[i] && !strchr(watch->paths[i], '.') )
            continue;
        snprintf(full, sizeof(full), "%s/%s", maped->content_dir, watch->paths[i]);
        exists = TRDir_Stat(full, &size, &mtime, &is_dir);
        if( watch_own_event(watch, watch->paths[i], watch->modified_only[i], exists, is_dir, size, mtime) == 0 )
            ToriRSMapEdChangeSet_Note(maped->changes, watch->paths[i]);
    }
    if( watch->sweep )
        ToriRSMapEdChangeSet_Lost(maped->changes);
#if defined(_WIN32)
    LeaveCriticalSection(&watch->lock);
#endif
}

/** REQ_CATALOG_REVALIDATE (the window regained focus): sweep the tree and
 *  rebuild the links now; answered at once with FACT_CATALOG_REVALIDATE
 *  (u32 status), the changes follow as FACT_CATALOG_CHANGED. */
static void
handle_catalog_revalidate(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdBuf out;
    memset(&out, 0, sizeof(out));
    if( maped->catalog )
        ToriRSMapEdCatalog_Revalidate(maped->catalog);
    if( maped->links_loaded )
    {
        maped->links_stale = 1;
        maped->links_stale_serial++;
    }
    ToriRSMapEd_PutU32(&out, EDITOR_HOST_OK);
    send_buf(session, TORIRSMAPED_FACT_CATALOG_REVALIDATE, &out);
    ToriRSMapEd_BufFree(&out);
}
