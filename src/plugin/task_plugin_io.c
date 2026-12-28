/*
 * The plugin layer's trips across the platform seam: the script manifest, the
 * scripts themselves, and the settings file.
 *
 * Tasks rather than fopen calls for the reason every other loader here is one:
 * the platform owns the disk, the IO queue is how anything asks it for work,
 * and the browser lane has no synchronous read at all -- Platform_IO_LoadItem
 * fails loudly there rather than pretending. A plugin system built on fopen
 * would be a native-only plugin system.
 *
 * Boot order matters and is the whole reason this is one task rather than
 * three:
 *
 *   1. the manifest names the scripts,
 *   2. each script is read and registered as a plugin,
 *   3. only then is the settings file decoded -- a section whose plugin has
 *      not registered yet would be applied to nothing, and a script would
 *      spend its first frames on defaults before jumping when its saved
 *      values arrived,
 *   4. and only then does anything start.
 */

#include "plugin/task_plugin_io.h"

#include "asyncio.h"
#include "plugin/torirs_plugin_host.h"
#include "plugin/torirs_plugin_lua.h"
#include "plugin/torirs_plugin_drive.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

#define PLUGIN_BOOT_MAX_SCRIPTS 32
#define PLUGIN_BOOT_NAME_MAX 64

char const*
PluginPrefs_Path(void)
{
    char const* configured = getenv("TORIRS_PLUGIN_PREFS");

    if( !configured )
        return PLUGIN_PREFS_DEFAULT_PATH;
    /* Empty means "do not touch the filesystem", matching TORIRS_PREFS: a
     * headless run must not inherit the last one's plugin state, and must not
     * leave a file behind either. */
    return *configured ? configured : NULL;
}

char const*
PluginManifest_Path(void)
{
    char const* configured = getenv("TORIRS_PLUGIN_MANIFEST");

    if( !configured )
        return PLUGIN_MANIFEST_DEFAULT_PATH;
    return *configured ? configured : NULL;
}

char const*
TestsManifest_Path(void)
{
    char const* configured = getenv("TORIRS_TESTS_MANIFEST");

    return configured && *configured ? configured : TESTS_MANIFEST_DEFAULT_PATH;
}

struct PluginBootEntry
{
    char name[PLUGIN_BOOT_NAME_MAX];
    char source[TORIRS_IOITEM_MAX_PATH];
    int enabled;
    /* budget=: the script's per-callback instruction ceiling, 0 = default. */
    int budget;
    /* memory_mb=: the script's Lua heap cap in MiB, 0 = default (16). */
    int memory_mb;
};

struct Task_PluginBoot
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct ToriRS_PluginHost* host;
    char manifest_path[TORIRS_IOITEM_MAX_PATH];
    char prefs_path[TORIRS_IOITEM_MAX_PATH];
    struct PluginBootEntry entries[PLUGIN_BOOT_MAX_SCRIPTS];
    int entry_count;
    int at;
    /* The quest driver ships as one chunk assembled from several files (the
     * sandbox has no `require`), so one manifest entry can be several reads.
     * Every other entry answers zero parts and takes the single-file path
     * below unchanged. */
    int part;
    int part_count;
};

/*
 * Parse the manifest: [plugin:name] sections carrying `source=` and an
 * optional `enabled=`.
 *
 * Hand-written rather than routed through 3rd/ini for the same reason the
 * config store is: this runs against a memory image the IO queue delivered,
 * not a path, and it has to tolerate keys it does not recognise rather than
 * failing the boot over one.
 */
static void
plugin_manifest_parse(struct Task_PluginBoot* task, char const* data, int size)
{
    char const* p = data;
    char const* end = data + size;
    int current = -1;

    assert(task);
    assert(data);

    while( p < end && task->entry_count < PLUGIN_BOOT_MAX_SCRIPTS )
    {
        char const* line = p;
        char const* line_end;

        while( p < end && *p != '\n' )
            p++;
        line_end = p;
        if( p < end )
            p++;

        while( line < line_end && (*line == ' ' || *line == '\t' || *line == '\r') )
            line++;
        while( line_end > line &&
               (line_end[-1] == ' ' || line_end[-1] == '\t' || line_end[-1] == '\r') )
            line_end--;
        if( line == line_end || *line == ';' || *line == '#' )
            continue;

        if( *line == '[' )
        {
            char const* close = line;
            char const* name;
            int len;

            while( close < line_end && *close != ']' )
                close++;
            if( close >= line_end )
                continue;

            name = line + 1;
            for( char const* c = name; c < close; c++ )
            {
                if( *c == ':' )
                {
                    name = c + 1;
                    break;
                }
            }
            len = (int)(close - name);
            if( len <= 0 )
                continue;
            if( len >= PLUGIN_BOOT_NAME_MAX )
                len = PLUGIN_BOOT_NAME_MAX - 1;

            current = task->entry_count++;
            memset(&task->entries[current], 0, sizeof(task->entries[current]));
            memcpy(task->entries[current].name, name, (size_t)len);
            task->entries[current].name[len] = '\0';
            task->entries[current].enabled = 1;
            continue;
        }

        if( current < 0 )
            continue;

        {
            char const* eq = line;
            char const* val;
            char key[32];
            int klen;
            int vlen;

            while( eq < line_end && *eq != '=' )
                eq++;
            if( eq >= line_end )
                continue;

            klen = (int)(eq - line);
            while( klen > 0 && (line[klen - 1] == ' ' || line[klen - 1] == '\t') )
                klen--;
            if( klen >= (int)sizeof(key) )
                klen = (int)sizeof(key) - 1;
            memcpy(key, line, (size_t)klen);
            key[klen] = '\0';

            val = eq + 1;
            while( val < line_end && (*val == ' ' || *val == '\t') )
                val++;
            vlen = (int)(line_end - val);
            if( vlen < 0 )
                vlen = 0;

            if( strcmp(key, "source") == 0 )
            {
                if( vlen >= TORIRS_IOITEM_MAX_PATH )
                    vlen = TORIRS_IOITEM_MAX_PATH - 1;
                memcpy(task->entries[current].source, val, (size_t)vlen);
                task->entries[current].source[vlen] = '\0';
            }
            else if( strcmp(key, "enabled") == 0 )
            {
                task->entries[current].enabled = (vlen > 0 && val[0] != '0');
            }
            else if( strcmp(key, "budget") == 0 )
            {
                task->entries[current].budget = (int)strtol(val, NULL, 10);
            }
            else if( strcmp(key, "memory_mb") == 0 )
            {
                task->entries[current].memory_mb = (int)strtol(val, NULL, 10);
            }
        }
    }
}

static enum ToriRS_TaskStep
Task_PluginBoot_Step(struct ToriRS_Task* task_base, struct ToriRS_Pass* pass)
{
    struct Task_PluginBoot* task = (struct Task_PluginBoot*)task_base;
    struct ToriRS_IOItem* item;

    PT_BEGIN(&task->pt);

    /* 1. The manifest. Absent is the ordinary case -- a client with no scripts
     *    installed -- so it is not reported. */
    if( task->manifest_path[0] )
    {
        ToriRS_IO_QueueScript(pass->door, &task->ask, task->manifest_path);
        TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

        item = &task->ask.item;
        if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
            plugin_manifest_parse(
                task, (char const*)IOITEM_DATA(item), IOITEM_DATA_SIZE(item));
        ToriRS_IO_ClearItem(item);
    }

    /* 2. Each script, in manifest order. A script that fails to read or fails
     *    to compile is reported and skipped: one broken plugin must not stop
     *    the others, or the client, from starting. */
    for( task->at = 0; task->at < task->entry_count; task->at++ )
    {
        if( !task->entries[task->at].source[0] )
        {
            TORIRS_LOG("plugin: manifest entry '%s' has no source=, skipped\n",
                task->entries[task->at].name);
            continue;
        }

        task->part_count = PluginDrive_ScriptPartCount(task->entries[task->at].name);
        if( task->part_count > 0 )
            PluginDrive_ComposeReset();
        for( task->part = 0; task->part < task->part_count; task->part++ )
        {
            /* Looked up again on each side of the yield: a local does not
             * survive PT_YIELD, so one read after it is whatever the stack
             * holds on the resuming call. */
            ToriRS_IO_QueueScript(pass->door, &task->ask,
                PluginDrive_ScriptPartPath(task->entries[task->at].name, task->part));
            TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

            item = &task->ask.item;
            if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
                PluginDrive_ComposeAppend(
                    (char const*)IOITEM_DATA(item), IOITEM_DATA_SIZE(item));
            else
                /* Loud: a missing part is a driver whose verbs are silently
                 * absent, which would surface as a quest test failing on a nil
                 * call thirty steps later. */
                TORIRS_ERR("plugin: quest driver part '%s' could not be read\n",
                    PluginDrive_ScriptPartPath(task->entries[task->at].name, task->part));
            ToriRS_IO_ClearItem(item);
        }

        ToriRS_IO_QueueScript(pass->door, &task->ask, task->entries[task->at].source);
        TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

        item = &task->ask.item;
        if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
        {
            /* The entry's own source is LAST: it is the only file with a
             * top-level `return plugin`, and a top-level return ends the
             * chunk. */
            char* composed = NULL;
            char const* source = (char const*)IOITEM_DATA(item);
            int source_length = IOITEM_DATA_SIZE(item);

            if( task->part_count > 0 )
            {
                PluginDrive_ComposeAppend(source, source_length);
                composed = PluginDrive_ComposeTake(&source_length);
                assert(composed);
                source = composed;
            }
            /* The manifest's enabled=0 is the script's DEFAULT, declared the
             * way a native plugin declares it, and not a state applied over
             * the settings: applied as state, it won every boot, and a player
             * who switched the script on found it off again -- the settings
             * file omits an enabled=1 the plugin did not declare as off. */
            /* A script that would not load is logged by AddScript. Its
             * module directory is its source path without ".lua":
             * plugins/quest_helper.lua reads plugins/quest_helper/<module>. */
            {
                struct PluginLuaScriptOptions options;
                char root[TORIRS_IOITEM_MAX_PATH];
                size_t rl = strlen(task->entries[task->at].source);
                snprintf(root, sizeof(root), "%s", task->entries[task->at].source);
                if( rl > 4 && strcmp(root + rl - 4, ".lua") == 0 )
                    root[rl - 4] = '\0';
                memset(&options, 0, sizeof(options));
                options.module_root = strlen(root) < 128 ? root : NULL;
                options.step_budget = task->entries[task->at].budget;
                options.memory_mb = task->entries[task->at].memory_mb;
                (void)PluginLua_AddScriptEx(
                    task->host,
                    task->entries[task->at].name,
                    source,
                    source_length,
                    task->entries[task->at].enabled ? 0u : TORIRS_PLUGIN_DISABLED_BY_DEFAULT,
                    &options);
            }
            ToriMem_Free(ToriMem_Plugins(), composed);
        }
        else
        {
            TORIRS_LOG("plugin: could not read script '%s' for '%s'\n",
                task->entries[task->at].source,
                task->entries[task->at].name);
        }
        ToriRS_IO_ClearItem(item);
    }

    /* 3. Settings, now that every plugin that owns a section exists. */
    if( task->prefs_path[0] )
    {
        ToriRS_IO_QueueFileRead(pass->door, &task->ask, task->prefs_path);
        TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

        item = &task->ask.item;
        if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
            PluginHost_ConfigDecode(task->host, IOITEM_DATA(item), IOITEM_DATA_SIZE(item));
        /* No file is a first launch, not an error. */
        ToriRS_IO_ClearItem(item);
    }

    /* 4. Start. Decoding above may have disabled some, which Start honours. */
    PluginHost_Start(task->host);
    /* Nothing has changed relative to what is on disk, and the decode itself
     * must not be what triggers a rewrite. */
    PluginHost_ConfigClearDirty(task->host);

    /*
     * One line saying what is actually running.
     *
     * A plugin layer that loads silently is one where "my script does nothing"
     * and "my script never loaded" look identical from the outside, which is
     * the first thing anyone writing one needs to tell apart. Disabled
     * plugins are listed too, with their reason, for the same reason.
     */
    {
        int const count = PluginHost_Count(task->host);
        int enabled = 0;

        for( int i = 0; i < count; i++ )
            enabled += PluginHost_IsEnabled(task->host, i) ? 1 : 0;

        TORIRS_LOG("plugin: %d of %d enabled", enabled, count);
        for( int i = 0; i < count; i++ )
        {
            char const* error = PluginHost_Error(task->host, i);
            TORIRS_LOG("%s%s%s",
                i == 0 ? " -- " : ", ",
                PluginHost_Name(task->host, i),
                PluginHost_IsEnabled(task->host, i) ? "" : " (off)");
            if( error )
                TORIRS_ERR(" [%s]", error);
        }
        fputc('\n', stderr);
    }

    PT_END(&task->pt);
}

/* The struct is the plugins group's: task_free's default free() is libc. */
static void
Task_PluginBoot_Free(struct ToriRS_Task* task_base)
{
    ToriRS_IO_Drop(&((struct Task_PluginBoot*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Plugins(), task_base);
}

static struct ToriRS_TaskVTable Task_PluginBoot_VTable = {
    .step = Task_PluginBoot_Step,
    .free = Task_PluginBoot_Free,
};

struct ToriRS_Task*
CreateTask_PluginBoot(
    struct ToriRS_PluginHost* host,
    char const* manifest_path,
    char const* prefs_path)
{
    struct Task_PluginBoot* task;

    assert(host);

    task = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*task));
    task->task.vtable = &Task_PluginBoot_VTable;
    strcpy(task->task.name, "PluginBoot");
    task->host = host;
    if( manifest_path )
        snprintf(task->manifest_path, sizeof(task->manifest_path), "%s", manifest_path);
    if( prefs_path )
        snprintf(task->prefs_path, sizeof(task->prefs_path), "%s", prefs_path);
    PT_INIT(&task->pt);
    return &task->task;
}

/* -------------------------------------------------------------- the assets */

/*
 * A plugin's own file, read or written.
 *
 * Two IO kinds and not one, because the two roots are genuinely different
 * things to the platform: the shipped copy is part of the install and is
 * resolved under the script directory (which the browser lane serves over the
 * network), while the saved copy is the player's and is named verbatim. A read
 * tries the saved copy first so that a plugin can ship a default and then
 * overwrite it without the name changing underneath it.
 */

struct Task_PluginAssetRead
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct ToriRS_PluginHost* host;
    char plugin[PLUGIN_BOOT_NAME_MAX];
    char asset[TORIRS_IOITEM_MAX_PATH];
    char saved_path[TORIRS_IOITEM_MAX_PATH];
    char shipped_path[TORIRS_IOITEM_MAX_PATH];
};

/* Hand the item's buffer to the host and detach it, so the ClearItem below
 * does not free bytes the host now owns. */
static void
plugin_asset_take(struct Task_PluginAssetRead* task, struct ToriRS_IOItem* item)
{
    assert(task);
    assert(item);
    PluginHost_AssetDeliver(
        task->host, task->plugin, task->asset, IOITEM_DATA(item), IOITEM_DATA_SIZE(item));
    IOITEM_DATA(item) = NULL;
    IOITEM_DATA_SIZE(item) = 0;
}

static enum ToriRS_TaskStep
Task_PluginAssetRead_Step(struct ToriRS_Task* task_base, struct ToriRS_Pass* pass)
{
    struct Task_PluginAssetRead* task = (struct Task_PluginAssetRead*)task_base;
    struct ToriRS_IOItem* item;

    PT_BEGIN(&task->pt);

    if( task->saved_path[0] )
    {
        ToriRS_IO_QueueFileRead(pass->door, &task->ask, task->saved_path);
        TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

        item = &task->ask.item;
        if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
        {
            plugin_asset_take(task, item);
            ToriRS_IO_ClearItem(item);
            PT_EXIT(&task->pt);
        }
        /* No saved copy is the ordinary case on a first run, not an error. */
        ToriRS_IO_ClearItem(item);
    }

    ToriRS_IO_QueueScript(pass->door, &task->ask, task->shipped_path);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    item = &task->ask.item;
    if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
        plugin_asset_take(task, item);
    else
    {
        /*
         * Reported as a failure rather than left silent. A plugin that asked
         * for an asset is waiting on the event, and "the file is not there" is
         * the answer it needs -- an asset_load that simply never comes back is
         * indistinguishable from one still in flight.
         *
         * Narration, not an error: the plugin is told through
         * PluginHost_AssetDeliver below either way, and a plugin that re-asks
         * every tick turns this into a per-frame write. Measured at 178 KB of
         * stderr per 30 s in-world on the XP target -- roughly one syscall a
         * frame restating a fact that had not changed. The delivery is the
         * contract; this line is for whoever is watching.
         */
        /* REPORT and not LOG. This is the line that explains why a frame
         * candidate cannot commit and the last valid frame remains visible.
         * Under NDEBUG, which is every
         * build that runs on a device, TORIRS_LOG compiles to nothing and this
         * was completely silent. @see the per-frame concern above: the delivery
         * below is the contract, and a plugin that re-asks every tick would
         * repeat this -- which is a reason to fix the re-asking, not to hide
         * the only line that explains an empty frame. */
        TORIRS_REPORT(
            "plugin: %s asset '%s' not found (%s, %s)\n",
            task->plugin,
            task->asset,
            task->saved_path[0] ? task->saved_path : "(no saved path)",
            task->shipped_path);
        PluginHost_AssetDeliver(task->host, task->plugin, task->asset, NULL, 0);
    }
    ToriRS_IO_ClearItem(item);

    PT_END(&task->pt);
}

/* The struct is the plugins group's: task_free's default free() is libc. */
static void
Task_PluginAssetRead_Free(struct ToriRS_Task* task_base)
{
    ToriRS_IO_Drop(&((struct Task_PluginAssetRead*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Plugins(), task_base);
}

static struct ToriRS_TaskVTable Task_PluginAssetRead_VTable = {
    .step = Task_PluginAssetRead_Step,
    .free = Task_PluginAssetRead_Free,
};

struct ToriRS_Task*
CreateTask_PluginAssetRead(
    struct ToriRS_PluginHost* host,
    char const* plugin_name,
    char const* asset_name,
    char const* saved_path)
{
    struct Task_PluginAssetRead* task;

    assert(host);
    assert(plugin_name);
    assert(asset_name);

    task = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*task));
    task->task.vtable = &Task_PluginAssetRead_VTable;
    strcpy(task->task.name, "PluginAssetRead");
    task->host = host;
    snprintf(task->plugin, sizeof(task->plugin), "%s", plugin_name);
    snprintf(task->asset, sizeof(task->asset), "%s", asset_name);
    if( saved_path )
        snprintf(task->saved_path, sizeof(task->saved_path), "%s", saved_path);
    snprintf(
        task->shipped_path,
        sizeof(task->shipped_path),
        "%s/%s/%s",
        PLUGIN_ASSET_SHIPPED_DIR,
        plugin_name,
        asset_name);
    PT_INIT(&task->pt);
    return &task->task;
}

/*
 * One script item, read and handed over. The Scripts tab's manifest and a
 * chosen test's source and fixture travel this way (torirs_plugin_drive.c,
 * api.drive.tests / api.drive.play): the same SCRIPT kind the plugin manifest
 * is, so whatever serves plugins/plugins.ini -- the filesystem natively, the
 * served script directory on the browser lane -- serves these too.
 */
struct Task_PluginScriptRead
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    char path[TORIRS_IOITEM_MAX_PATH];
    int serial;
    PluginScriptReadDeliver deliver;
    void* user;
};

static enum ToriRS_TaskStep
Task_PluginScriptRead_Step(struct ToriRS_Task* task_base, struct ToriRS_Pass* pass)
{
    struct Task_PluginScriptRead* task = (struct Task_PluginScriptRead*)task_base;
    struct ToriRS_IOItem* item;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueScript(pass->door, &task->ask, task->path);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    item = &task->ask.item;
    if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
    {
        /* Detached: the deliverer owns the buffer now, and the ClearItem
         * below must not free it. */
        void* data = IOITEM_DATA(item);
        int const size = IOITEM_DATA_SIZE(item);
        IOITEM_DATA(item) = NULL;
        IOITEM_DATA_SIZE(item) = 0;
        task->deliver(task->user, task->serial, task->path, data, size);
    }
    else
    {
        TORIRS_REPORT("plugin: script item '%s' not found\n", task->path);
        task->deliver(task->user, task->serial, task->path, NULL, 0);
    }
    ToriRS_IO_ClearItem(item);

    PT_END(&task->pt);
}

/* The struct is the plugins group's: task_free's default free() is libc. */
static void
Task_PluginScriptRead_Free(struct ToriRS_Task* task_base)
{
    ToriRS_IO_Drop(&((struct Task_PluginScriptRead*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Plugins(), task_base);
}

static struct ToriRS_TaskVTable Task_PluginScriptRead_VTable = {
    .step = Task_PluginScriptRead_Step,
    .free = Task_PluginScriptRead_Free,
};

struct ToriRS_Task*
CreateTask_PluginScriptRead(
    char const* path,
    int serial,
    PluginScriptReadDeliver deliver,
    void* user)
{
    struct Task_PluginScriptRead* task;

    assert(path);
    assert(path[0]);
    assert(strlen(path) < TORIRS_IOITEM_MAX_PATH);
    assert(deliver);

    task = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*task));
    task->task.vtable = &Task_PluginScriptRead_VTable;
    strcpy(task->task.name, "PluginScriptRead");
    snprintf(task->path, sizeof(task->path), "%s", path);
    task->serial = serial;
    task->deliver = deliver;
    task->user = user;
    PT_INIT(&task->pt);
    return &task->task;
}

/*
 * One launch request (raid seam37; the header). The body is the task's own
 * copy, LENT to the item across the yield (platform_x_io.c answers it in
 * place: the answer replaces `data`, the body stays ours and dies in Free).
 */
struct Task_PluginLaunch
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    char path[TORIRS_IOITEM_MAX_PATH];
    char* body;
    int size;
    int serial;
    PluginScriptReadDeliver deliver;
    void* user;
};

static enum ToriRS_TaskStep
Task_PluginLaunch_Step(struct ToriRS_Task* task_base, struct ToriRS_Pass* pass)
{
    struct Task_PluginLaunch* task = (struct Task_PluginLaunch*)task_base;
    struct ToriRS_IOItem* item;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueScript(pass->door, &task->ask, task->path);
    item = &task->ask.item;
    item->data = task->body;
    item->data_size = task->size;
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    item = &task->ask.item;
    if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) && IOITEM_DATA(item) != task->body )
    {
        void* data = IOITEM_DATA(item);
        int const size = IOITEM_DATA_SIZE(item);
        IOITEM_DATA(item) = NULL;
        IOITEM_DATA_SIZE(item) = 0;
        task->deliver(task->user, task->serial, task->path, data, size);
    }
    else
    {
        /* Never answered in place: the body is still lent, not an answer. */
        if( IOITEM_DATA(item) == task->body )
        {
            IOITEM_DATA(item) = NULL;
            IOITEM_DATA_SIZE(item) = 0;
        }
        TORIRS_REPORT("plugin: service item '%s' had no answer\n", task->path);
        task->deliver(task->user, task->serial, task->path, NULL, 0);
    }
    ToriRS_IO_ClearItem(item);

    PT_END(&task->pt);
}

static void
Task_PluginLaunch_Free(struct ToriRS_Task* task_base)
{
    struct Task_PluginLaunch* task = (struct Task_PluginLaunch*)task_base;
    ToriMem_Free(ToriMem_Plugins(), task->body);
    task->body = NULL;
    ToriRS_IO_Drop(&((struct Task_PluginLaunch*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Plugins(), task);
}

static struct ToriRS_TaskVTable Task_PluginLaunch_VTable = {
    .step = Task_PluginLaunch_Step,
    .free = Task_PluginLaunch_Free,
};

/* One request to an in-process service: `<service>/<verb>` with the body
 * lent. The launch service and the files service travel identically and
 * differ only in which executor branch answers the prefix. */
static struct ToriRS_Task*
plugin_service_task_new(
    char const* service,
    char const* task_name,
    char const* verb,
    char const* body,
    int size,
    int serial,
    PluginScriptReadDeliver deliver,
    void* user)
{
    struct Task_PluginLaunch* task;

    assert(service);
    assert(verb);
    assert(verb[0]);
    assert(size >= 0);
    if( size > 0 )
        assert(body);
    assert(deliver);
    assert(strlen(service) + 1 + strlen(verb) < TORIRS_IOITEM_MAX_PATH);

    task = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*task));
    task->task.vtable = &Task_PluginLaunch_VTable;
    snprintf(task->task.name, sizeof(task->task.name), "%s", task_name);
    snprintf(task->path, sizeof(task->path), "%s/%s", service, verb);
    task->body = ToriMem_Alloc(ToriMem_Plugins(), (size_t)size + 1);
    if( size > 0 )
        memcpy(task->body, body, (size_t)size);
    task->body[size] = '\0';
    task->size = size;
    task->serial = serial;
    task->deliver = deliver;
    task->user = user;
    PT_INIT(&task->pt);
    return &task->task;
}

struct ToriRS_Task*
CreateTask_PluginLaunch(
    char const* verb,
    char const* body,
    int size,
    int serial,
    PluginScriptReadDeliver deliver,
    void* user)
{
    return plugin_service_task_new(
        "launch", "PluginLaunch", verb, body, size, serial, deliver, user);
}

struct ToriRS_Task*
CreateTask_PluginFiles(
    char const* verb,
    char const* body,
    int size,
    int serial,
    PluginScriptReadDeliver deliver,
    void* user)
{
    return plugin_service_task_new(
        "files", "PluginFiles", verb, body, size, serial, deliver, user);
}

struct Task_PluginFileRead
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    char path[TORIRS_IOITEM_MAX_PATH];
    int serial;
    PluginScriptReadDeliver deliver;
    void* user;
};

static enum ToriRS_TaskStep
Task_PluginFileRead_Step(struct ToriRS_Task* task_base, struct ToriRS_Pass* pass)
{
    struct Task_PluginFileRead* task = (struct Task_PluginFileRead*)task_base;
    struct ToriRS_IOItem* item;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueFileRead(pass->door, &task->ask, task->path);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    item = &task->ask.item;
    if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
    {
        void* data = IOITEM_DATA(item);
        int const size = IOITEM_DATA_SIZE(item);
        IOITEM_DATA(item) = NULL;
        IOITEM_DATA_SIZE(item) = 0;
        task->deliver(task->user, task->serial, task->path, data, size);
    }
    else
        task->deliver(task->user, task->serial, task->path, NULL, 0);
    ToriRS_IO_ClearItem(item);

    PT_END(&task->pt);
}

static void
Task_PluginFileRead_Free(struct ToriRS_Task* task_base)
{
    ToriRS_IO_Drop(&((struct Task_PluginFileRead*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Plugins(), task_base);
}

static struct ToriRS_TaskVTable Task_PluginFileRead_VTable = {
    .step = Task_PluginFileRead_Step,
    .free = Task_PluginFileRead_Free,
};

struct ToriRS_Task*
CreateTask_PluginFileRead(
    char const* path,
    int serial,
    PluginScriptReadDeliver deliver,
    void* user)
{
    struct Task_PluginFileRead* task;

    assert(path && *path);
    assert(deliver);

    task = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*task));
    task->task.vtable = &Task_PluginFileRead_VTable;
    strcpy(task->task.name, "PluginFileRead");
    snprintf(task->path, sizeof(task->path), "%s", path);
    task->serial = serial;
    task->deliver = deliver;
    task->user = user;
    PT_INIT(&task->pt);
    return &task->task;
}

struct Task_PluginAssetWrite
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    char path[TORIRS_IOITEM_MAX_PATH];
    /* Owned, for the reason Task_PluginSave's copy is: the IO item borrows it
     * across the yield, and the plugin's buffer is not ours to keep. */
    void* data;
    int size;
};

static enum ToriRS_TaskStep
Task_PluginAssetWrite_Step(struct ToriRS_Task* task_base, struct ToriRS_Pass* pass)
{
    struct Task_PluginAssetWrite* task = (struct Task_PluginAssetWrite*)task_base;
    struct ToriRS_IOItem* item;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueFileWrite(pass->door, &task->ask, task->path, task->data, task->size);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    item = &task->ask.item;
    if( IOITEM_ERROR_CODE(item) != 0 )
        TORIRS_LOG("plugin: could not write asset to %s\n", task->path);
    ToriRS_IO_ClearItem(item);

    PT_END(&task->pt);
}

static void
Task_PluginAssetWrite_Free(struct ToriRS_Task* task_base)
{
    struct Task_PluginAssetWrite* task = (struct Task_PluginAssetWrite*)task_base;
    ToriMem_Free(ToriMem_Plugins(), task->data);
    task->data = NULL;
    ToriRS_IO_Drop(&((struct Task_PluginAssetWrite*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Plugins(), task);
}

static struct ToriRS_TaskVTable Task_PluginAssetWrite_VTable = {
    .step = Task_PluginAssetWrite_Step,
    .free = Task_PluginAssetWrite_Free,
};

struct ToriRS_Task*
CreateTask_PluginAssetWrite(
    char const* saved_path,
    void const* data,
    int size)
{
    struct Task_PluginAssetWrite* task;

    assert(saved_path && *saved_path);
    assert(data || size == 0);
    assert(size >= 0);

    task = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*task));
    task->task.vtable = &Task_PluginAssetWrite_VTable;
    strcpy(task->task.name, "PluginAssetWrite");
    snprintf(task->path, sizeof(task->path), "%s", saved_path);
    task->size = size;
    if( size > 0 )
    {
        task->data = ToriMem_Alloc(ToriMem_Plugins(), (size_t)size);
        memcpy(task->data, data, (size_t)size);
    }
    PT_INIT(&task->pt);
    return &task->task;
}

/* --------------------------------------------------------------- the save */

struct Task_PluginSave
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    char path[TORIRS_IOITEM_MAX_PATH];
    /* The encoded image, snapshotted at CREATION time rather than at the
     * yield: the store keeps changing while a slider is being dragged, and the
     * bytes the platform is handed have to be the ones this save was asked
     * for. Borrowed by the IO item, so it must outlive the yield -- which is
     * exactly why it is owned here and freed in _Free. */
    void* data;
    int size;
};

static enum ToriRS_TaskStep
Task_PluginSave_Step(struct ToriRS_Task* task_base, struct ToriRS_Pass* pass)
{
    struct Task_PluginSave* task = (struct Task_PluginSave*)task_base;
    struct ToriRS_IOItem* item;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueFileWrite(pass->door, &task->ask, task->path, task->data, task->size);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    item = &task->ask.item;
    if( IOITEM_ERROR_CODE(item) != 0 )
        TORIRS_LOG("plugin: could not write settings to %s\n", task->path);
    ToriRS_IO_ClearItem(item);

    PT_END(&task->pt);
}

static void
Task_PluginSave_Free(struct ToriRS_Task* task_base)
{
    struct Task_PluginSave* task = (struct Task_PluginSave*)task_base;
    ToriMem_Free(ToriMem_Plugins(), task->data);
    task->data = NULL;
    ToriRS_IO_Drop(&((struct Task_PluginSave*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Plugins(), task);
}

static struct ToriRS_TaskVTable Task_PluginSave_VTable = {
    .step = Task_PluginSave_Step,
    .free = Task_PluginSave_Free,
};

struct ToriRS_Task*
CreateTask_PluginSave(struct ToriRS_PluginHost const* host, char const* path)
{
    struct Task_PluginSave* task;

    assert(host);
    assert(path && *path);

    task = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*task));
    task->task.vtable = &Task_PluginSave_VTable;
    strcpy(task->task.name, "PluginSave");
    snprintf(task->path, sizeof(task->path), "%s", path);
    PluginHost_ConfigEncode(host, &task->data, &task->size);
    PT_INIT(&task->pt);
    return &task->task;
}
