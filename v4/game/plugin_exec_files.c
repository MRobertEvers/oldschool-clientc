/*
 * PluginExec, of files: what a plugin ships and keeps, its scripts, screenshots.
 *
 * Each is a Task that waits for the platform. What it has read is told on the main strand, for a
 * plugin that hears of it may change the game.
 */
#include "game/core.h"
#include "game/plugin_changes.h"
#include "io/io_door.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "plugin/task_plugin_io.h"
#include "plugins/plugins.h"
#include "scheduler/game_core_scheduler.h"
#include "task/asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef void (*TellScript)(
    void* user,
    int serial,
    char const* path,
    void* data,
    int size);

/* Whom an answer is for. `data` is given away with it; NULL: there is no such file. */
struct PluginFileResult
{
    enum
    {
        PLUGIN_FILE_ASSET,
        PLUGIN_FILE_SCRIPT,
        PLUGIN_FILE_LIST,
        PLUGIN_FILE_CAPTURE
    } kind;
    int serial;
    char plugin[TORIRS_PLUGIN_NAME_MAX];
    char name[TORIRS_IOITEM_MAX_PATH];
    TellScript callback;
    void* callback_user;
    void* data; /* ToriMem_Net */
    int size;
};

struct Task_PluginFileResult
{
    struct ToriRS_Task task;
    struct GameCore* core;
    struct PluginFileResult answer;
};

static enum ToriRS_TaskStep
plugin_file_result_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_PluginFileResult* const self = (struct Task_PluginFileResult*)task;
    struct ToriRS_PluginHost* const host = self->core->plugins->host;
    struct PluginFileResult const a = self->answer;

    (void)pass;
    self->answer.data = NULL;
    if( a.kind == PLUGIN_FILE_ASSET )
        PluginHost_AssetDeliver(host, a.plugin, a.name, a.data, a.size);
    else if( a.kind == PLUGIN_FILE_SCRIPT )
        a.callback(a.callback_user, a.serial, a.name, a.data, a.size);
    else if( a.kind == PLUGIN_FILE_LIST )
        PluginHost_FilesDeliver(host, a.serial, a.data, a.size);
    else
        PluginHost_CaptureDeliver(host, a.serial, a.data, a.size);
    return TORIRS_STEP_DONE;
}

static void
plugin_file_result_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Net(), ((struct Task_PluginFileResult*)task)->answer.data);
    ToriMem_Free(ToriMem_Plugins(), task);
}

static void
post_file_result(
    struct GameCore* core,
    struct PluginFileResult const* answer)
{
    static struct ToriRS_TaskVTable const k_answer = { .step = plugin_file_result_step,
                                                       .free = plugin_file_result_free };
    struct Task_PluginFileResult* const self = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_answer;
    snprintf(self->task.name, sizeof(self->task.name), "PluginAnswer");
    self->core = core;
    self->answer = *answer;
    Strand_PostTask(core->main_strand, &self->task);
}

/* Reads `file`, one of the player's own; and if it is not there `script`, one that is shipped.
 * Either may be "". */
struct Task_PluginRead
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk io_request;
    struct pt pt;
    struct GameCore* core;
    struct PluginFileResult answer;
    char file[TORIRS_IOITEM_MAX_PATH];
    char script[TORIRS_IOITEM_MAX_PATH];
};

/* What was read is the answer's from here on. */
static void
take_read_data(struct Task_PluginRead* self)
{
    struct ToriRS_IOItem* const item = &self->io_request.item;

    if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
    {
        self->answer.data = IOITEM_DATA(item);
        self->answer.size = IOITEM_DATA_SIZE(item);
        IOITEM_DATA(item) = NULL;
        IOITEM_DATA_SIZE(item) = 0;
    }
    ToriRS_IO_ClearItem(item);
}

static enum ToriRS_TaskStep
plugin_read_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_PluginRead* const self = (struct Task_PluginRead*)task;

    PT_BEGIN(&self->pt);
    if( self->file[0] )
    {
        ToriRS_IO_QueueFileRead(pass->door, &self->io_request, self->file);
        TASK_AWAIT_READ(self, &self->io_request);
        take_read_data(self);
    }
    if( !self->answer.data && self->script[0] )
    {
        ToriRS_IO_QueueScript(pass->door, &self->io_request, self->script);
        TASK_AWAIT_READ(self, &self->io_request);
        take_read_data(self);
    }
    if( !self->answer.data && self->answer.kind == PLUGIN_FILE_ASSET )
        TORIRS_LOG("plugins: %s has no file %s\n", self->answer.plugin, self->answer.name);
    post_file_result(self->core, &self->answer);
    PT_END(&self->pt);
}

static void
plugin_read_free(struct ToriRS_Task* task)
{
    ToriRS_IO_Drop(&((struct Task_PluginRead*)task)->io_request, task->completed);
    ToriMem_Free(ToriMem_Plugins(), task);
}

static struct Task_PluginRead*
new_plugin_read(
    struct GameCore* core,
    struct PluginFileResult const* answer)
{
    static struct ToriRS_TaskVTable const k_read = { .step = plugin_read_step,
                                                     .free = plugin_read_free };
    struct Task_PluginRead* const self = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_read;
    snprintf(self->task.name, sizeof(self->task.name), "PluginRead");
    self->core = core;
    self->answer = *answer;
    PT_INIT(&self->pt);
    return self;
}

/* ---- what the table asks ---- */

static int
asset_read(
    void* user,
    char const* plugin,
    char const* name)
{
    struct GameCore* const core = user;
    struct PluginFileResult answer = { .kind = PLUGIN_FILE_ASSET };
    struct Task_PluginRead* read;

    snprintf(answer.plugin, sizeof(answer.plugin), "%s", plugin);
    snprintf(answer.name, sizeof(answer.name), "%s", name);
    read = new_plugin_read(core, &answer);
    (void)Plugins_FilePath(core->plugins, plugin, name, read->file, sizeof(read->file));
    snprintf(
        read->script, sizeof(read->script), "%s/%s/%s", PLUGIN_ASSET_SHIPPED_DIR, plugin, name);
    GameCoreScheduler_StartTask(core->scheduler, &read->task);
    return 1;
}

static int
script_read(
    void* user,
    char const* path,
    int serial,
    TellScript tell,
    void* tell_user)
{
    struct GameCore* const core = user;
    struct PluginFileResult answer = {
        .kind = PLUGIN_FILE_SCRIPT, .serial = serial, .callback = tell, .callback_user = tell_user
    };
    struct Task_PluginRead* read;

    snprintf(answer.name, sizeof(answer.name), "%s", path);
    read = new_plugin_read(core, &answer);
    snprintf(read->script, sizeof(read->script), "%s", path);
    GameCoreScheduler_StartTask(core->scheduler, &read->task);
    return 1;
}

static int
capture_read(
    void* user,
    int serial,
    char const* path)
{
    struct GameCore* const core = user;
    struct PluginFileResult const answer = { .kind = PLUGIN_FILE_CAPTURE, .serial = serial };
    struct Task_PluginRead* const read = new_plugin_read(core, &answer);

    snprintf(read->file, sizeof(read->file), "%s", path);
    GameCoreScheduler_StartTask(core->scheduler, &read->task);
    return 1;
}

static int
asset_write(
    void* user,
    char const* plugin,
    char const* name,
    void const* data,
    int size)
{
    struct GameCore* const core = user;
    char path[TORIRS_IOITEM_MAX_PATH];

    if( !Plugins_FilePath(core->plugins, plugin, name, path, sizeof(path)) )
        return 0;
    Strand_PostTask(core->save_strand, CreateTask_PluginAssetWrite(path, data, size));
    return 1;
}

/* v3's Task: the platform's list of files, its folder chooser ... */
static void
handle_files_result(
    void* core,
    int serial,
    char const* path,
    void* data,
    int size)
{
    (void)path;
    post_file_result(
        core,
        &(struct PluginFileResult){
            .kind = PLUGIN_FILE_LIST, .serial = serial, .data = data, .size = size });
}

static int
files_request(
    void* user,
    int serial,
    char const* verb,
    char const* body,
    int size)
{
    GameCoreScheduler_StartTask(
        ((struct GameCore*)user)->scheduler,
        CreateTask_PluginFiles(verb, body, size, serial, handle_files_result, user));
    return 1;
}

/* ---- what goes to the platform with a picture ---- */

/* `folder` "": the plugin's own. */
static bool
make_screenshot_path(
    struct GameCore* core,
    char const* plugin,
    char const* folder,
    char const* name,
    char* out,
    int size)
{
    char in[TORIRS_IOITEM_MAX_PATH];

    if( folder && folder[0] == '/' )
        snprintf(out, (size_t)size, "%s/%s", folder, name);
    else
    {
        if( !Plugins_FilePath(core->plugins, plugin, "", in, sizeof(in)) )
            return false;
        snprintf(
            out,
            (size_t)size,
            "%s%s%s%s",
            in,
            folder ? folder : "",
            folder && folder[0] ? "/" : "",
            name);
    }
    return true;
}

static int
request_screenshot(
    void* user,
    char const* plugin,
    char const* folder,
    char const* name,
    char* out_path,
    int size)
{
    struct GameCore* const core = user;
    struct Plugins* const p = core->plugins;

    out_path[0] = '\0';
    if( p->screenshot_count == PLUGIN_MAX_SCREENSHOTS )
        return 0;
    if( !p->screenshots )
        p->screenshots =
            ToriMem_Calloc(ToriMem_Plugins(), PLUGIN_MAX_SCREENSHOTS, sizeof(*p->screenshots));
    assert(p->screenshots);
    if( !make_screenshot_path(
            core,
            plugin,
            folder,
            name,
            p->screenshots[p->screenshot_count].path,
            sizeof(p->screenshots->path)) )
        return 0;
    snprintf(out_path, (size_t)size, "%s", p->screenshots[p->screenshot_count++].path);
    core->picture_dirty = true;
    return 1;
}

static int
capture_root(
    void* user,
    char const* plugin,
    char const* folder,
    char* out,
    int size)
{
    struct GameCore* const core = user;
    size_t length;

    out[0] = '\0';
    if( !make_screenshot_path(core, plugin, folder, "", out, size) )
        return PLUGIN_CAPTURE_STORE_NONE;
    length = strlen(out);
    while( length > 1 && out[length - 1] == '/' )
        out[--length] = '\0';
    return core->features.downloads_files ? PLUGIN_CAPTURE_STORE_BROWSER
                                          : PLUGIN_CAPTURE_STORE_FOLDER;
}

static int
open_url(
    void* user,
    char const* url)
{
    struct GameCore* const core = user;

    if( core->plugins->open_url[0] )
        return TORIRS_RESULT_CONFLICT;
    snprintf(core->plugins->open_url, sizeof(core->plugins->open_url), "%s", url);
    core->picture_dirty = true;
    return TORIRS_RESULT_OK;
}

void
GameCore_CollectPluginRequests(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;
    struct Plugins* const p = core->plugins;
    static char url[sizeof(p->open_url)]; /* good to the next picture */

    picture->screenshot_count = 0;
    picture->open_url = NULL;
    if( !p )
        return;
    picture->screenshots = p->screenshots;
    picture->screenshot_count = p->screenshot_count;
    p->screenshot_count = 0;
    if( !p->open_url[0] )
        return;
    memcpy(url, p->open_url, sizeof(url));
    picture->open_url = url;
    p->open_url[0] = '\0';
}

void
PluginExec_Files(struct ToriRS_PluginEngine* t)
{
    t->asset_read = asset_read;
    t->asset_write = asset_write;
    t->script_read = script_read;
    t->capture_read = capture_read;
    t->files_request = files_request;
    t->screenshot = request_screenshot;
    t->capture_root = capture_root;
    t->open_url = open_url;
}
