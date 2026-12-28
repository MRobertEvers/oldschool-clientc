/*
 * The editor layout file through the IO queue. task_editor_layout_io.h has
 * the contract; src/game/task_prefs_io.c is the pattern (and the reason a
 * settings write is never an fopen in the frame loop).
 */

#include "editor/task_editor_layout_io.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct Task_EditorLayoutLoad
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct EditorLayoutLoad* out;
    char path[TORIRS_IOITEM_MAX_PATH];
    /* Read only after the yield; a protothread local would not survive it. */
    struct ToriRS_IOItem* item;
};

static enum ToriRS_TaskStep
Task_EditorLayoutLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_EditorLayoutLoad* task = (struct Task_EditorLayoutLoad*)task_base;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueFileRead(pass->door, &task->ask, task->path);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    task->item = &task->ask.item;
    if( IOITEM_ERROR_CODE(task->item) == 0 && IOITEM_DATA(task->item) && IOITEM_DATA_SIZE(task->item) > 0 )
        task->out->found =
            EditorLayout_Decode(&task->out->file, IOITEM_DATA(task->item), IOITEM_DATA_SIZE(task->item));
    /* No file is a first launch, not an error. */
    ToriRS_IO_ClearItem(task->item);
    task->out->done = 1;

    PT_END(&task->pt);
}

static void
Task_EditorLayoutLoad_Free(struct ToriRS_Task* task_base)
{
    ToriRS_IO_Drop(&((struct Task_EditorLayoutLoad*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Process(), task_base);
}

static struct ToriRS_TaskVTable Task_EditorLayoutLoad_VTable = {
    .step = Task_EditorLayoutLoad_Step,
    .free = Task_EditorLayoutLoad_Free,
};

struct ToriRS_Task*
CreateTask_EditorLayoutLoad(
    struct EditorLayoutLoad* out,
    const char* path)
{
    struct Task_EditorLayoutLoad* task;

    assert(out);
    assert(path);
    assert(path[0]);
    assert(strlen(path) < TORIRS_IOITEM_MAX_PATH);

    out->done = 0;
    out->found = 0;
    EditorLayout_Clear(&out->file);
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_EditorLayoutLoad_VTable;
    snprintf(task->task.name, sizeof(task->task.name), "%s", "EditorLayoutLoad");
    task->out = out;
    snprintf(task->path, sizeof(task->path), "%s", path);
    PT_INIT(&task->pt);
    return &task->task;
}

struct Task_EditorLayoutSave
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
Task_EditorLayoutSave_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_EditorLayoutSave* task = (struct Task_EditorLayoutSave*)task_base;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueFileWrite(pass->door, &task->ask, task->path, task->data, task->size);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);

    task->item = &task->ask.item;
    if( IOITEM_ERROR_CODE(task->item) != 0 )
        TORIRS_LOG("editor: could not write the layout to %s\n", task->path);
    ToriRS_IO_ClearItem(task->item);

    PT_END(&task->pt);
}

static void
Task_EditorLayoutSave_Free(struct ToriRS_Task* task_base)
{
    struct Task_EditorLayoutSave* task = (struct Task_EditorLayoutSave*)task_base;

    ToriMem_Free(ToriMem_Process(), task->data);
    ToriRS_IO_Drop(&((struct Task_EditorLayoutSave*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable Task_EditorLayoutSave_VTable = {
    .step = Task_EditorLayoutSave_Step,
    .free = Task_EditorLayoutSave_Free,
};

struct ToriRS_Task*
CreateTask_EditorLayoutSave(
    const struct EditorLayoutFile* file,
    const char* path)
{
    struct Task_EditorLayoutSave* task;

    assert(file);
    assert(path);
    assert(path[0]);
    assert(strlen(path) < TORIRS_IOITEM_MAX_PATH);

    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_EditorLayoutSave_VTable;
    snprintf(task->task.name, sizeof(task->task.name), "%s", "EditorLayoutSave");
    snprintf(task->path, sizeof(task->path), "%s", path);
    EditorLayout_Encode(file, &task->data, &task->size);
    PT_INIT(&task->pt);
    return &task->task;
}
