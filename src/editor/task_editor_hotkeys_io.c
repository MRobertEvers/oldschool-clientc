/*
 * editor_hotkeys.ini through the IO queue. task_editor_hotkeys_io.h has the
 * contract; task_editor_layout_io.c is the same shape for the layout file.
 */

#include "editor/task_editor_hotkeys_io.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct Task_EditorHotkeysLoad
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct EditorHotkeysLoad* out;
    char path[TORIRS_IOITEM_MAX_PATH];
    /* Read only after the yield; a protothread local would not survive it. */
    struct ToriRS_IOItem* item;
};

static enum ToriRS_TaskStep
Task_EditorHotkeysLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_EditorHotkeysLoad* task = (struct Task_EditorHotkeysLoad*)task_base;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueFileRead(pass->door, &task->ask, task->path);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    task->item = &task->ask.item;
    if( IOITEM_ERROR_CODE(task->item) == 0 && IOITEM_DATA(task->item) && IOITEM_DATA_SIZE(task->item) > 0 )
    {
        (void)Editor_HotkeysDecode(
            &task->out->hotkeys, IOITEM_DATA(task->item), IOITEM_DATA_SIZE(task->item), &task->out->report);
        task->out->found = 1;
    }
    /* No file is a first launch, not an error. */
    ToriRS_IO_ClearItem(task->item);
    task->out->done = 1;

    PT_END(&task->pt);
}

static void
Task_EditorHotkeysLoad_Free(struct ToriRS_Task* task_base)
{
    ToriRS_IO_Drop(&((struct Task_EditorHotkeysLoad*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Process(), task_base);
}

static struct ToriRS_TaskVTable Task_EditorHotkeysLoad_VTable = {
    .step = Task_EditorHotkeysLoad_Step,
    .free = Task_EditorHotkeysLoad_Free,
};

struct ToriRS_Task*
CreateTask_EditorHotkeysLoad(
    struct EditorHotkeysLoad* out,
    const char* path)
{
    struct Task_EditorHotkeysLoad* task;

    assert(out);
    assert(path);
    assert(path[0]);
    assert(strlen(path) < TORIRS_IOITEM_MAX_PATH);

    out->done = 0;
    out->found = 0;
    Editor_HotkeysInit(&out->hotkeys);
    memset(&out->report, 0, sizeof(out->report));
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_EditorHotkeysLoad_VTable;
    snprintf(task->task.name, sizeof(task->task.name), "%s", "EditorHotkeysLoad");
    task->out = out;
    snprintf(task->path, sizeof(task->path), "%s", path);
    PT_INIT(&task->pt);
    return &task->task;
}

struct Task_EditorHotkeysSave
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    char path[TORIRS_IOITEM_MAX_PATH];
    struct ToriRS_IOItem* item;
    /** The encoded file, this task's: the write borrows it across the yield. */
    char* data;
    int size;
};

static enum ToriRS_TaskStep
Task_EditorHotkeysSave_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_EditorHotkeysSave* task = (struct Task_EditorHotkeysSave*)task_base;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueFileWrite(pass->door, &task->ask, task->path, task->data, task->size);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    task->item = &task->ask.item;
    if( IOITEM_ERROR_CODE(task->item) != 0 )
        TORIRS_LOG("editor: could not write the hotkeys to %s\n", task->path);
    ToriRS_IO_ClearItem(task->item);

    PT_END(&task->pt);
}

static void
Task_EditorHotkeysSave_Free(struct ToriRS_Task* task_base)
{
    struct Task_EditorHotkeysSave* task = (struct Task_EditorHotkeysSave*)task_base;

    ToriMem_Free(ToriMem_Process(), task->data);
    ToriRS_IO_Drop(&((struct Task_EditorHotkeysSave*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable Task_EditorHotkeysSave_VTable = {
    .step = Task_EditorHotkeysSave_Step,
    .free = Task_EditorHotkeysSave_Free,
};

struct ToriRS_Task*
CreateTask_EditorHotkeysSave(
    const struct Editor_Hotkeys* hotkeys,
    const char* path)
{
    struct Task_EditorHotkeysSave* task;

    assert(hotkeys);
    assert(path);
    assert(path[0]);
    assert(strlen(path) < TORIRS_IOITEM_MAX_PATH);

    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_EditorHotkeysSave_VTable;
    snprintf(task->task.name, sizeof(task->task.name), "%s", "EditorHotkeysSave");
    snprintf(task->path, sizeof(task->path), "%s", path);
    Editor_HotkeysEncode(hotkeys, &task->data, &task->size);
    PT_INIT(&task->pt);
    return &task->task;
}
