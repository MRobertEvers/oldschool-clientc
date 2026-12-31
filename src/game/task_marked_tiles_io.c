/* The file of marked tiles across the platform seam. As task_prefs_io.c, for its reasons. */
#include "game/rs_marked_tiles.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct Task_MarkedTilesLoad
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct RS_MarkedTiles* marks;
};

static enum ToriRS_TaskStep
Task_MarkedTilesLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_MarkedTilesLoad* task = (struct Task_MarkedTilesLoad*)task_base;
    struct ToriRS_IOItem* item;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueFileRead(pass->door, &task->ask, task->marks->file);
    TASK_AWAIT_READ(task, &task->ask);

    item = &task->ask.item;
    if( IOITEM_ERROR_CODE(item) == 0 && IOITEM_DATA(item) )
        RS_MarkedTiles_Decode(task->marks, IOITEM_DATA(item), IOITEM_DATA_SIZE(item));
    ToriRS_IO_ClearItem(item);

    PT_END(&task->pt);
}

static void
Task_MarkedTilesLoad_Free(struct ToriRS_Task* task_base)
{
    ToriRS_IO_Drop(&((struct Task_MarkedTilesLoad*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Process(), task_base);
}

static struct ToriRS_TaskVTable Task_MarkedTilesLoad_VTable = {
    .step = Task_MarkedTilesLoad_Step,
    .free = Task_MarkedTilesLoad_Free,
};

struct ToriRS_Task*
CreateTask_MarkedTilesLoad(struct RS_MarkedTiles* marks)
{
    struct Task_MarkedTilesLoad* task;

    assert(marks);
    if( !marks->file[0] )
        return NULL;
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_MarkedTilesLoad_VTable;
    strcpy(task->task.name, "MarkedTilesLoad");
    task->marks = marks;
    PT_INIT(&task->pt);
    return &task->task;
}

struct Task_MarkedTilesSave
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    char file[TORIRS_IOITEM_MAX_PATH];
    /** This task's: the write only borrows it. */
    void* text;
    int size;
};

static enum ToriRS_TaskStep
Task_MarkedTilesSave_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_MarkedTilesSave* task = (struct Task_MarkedTilesSave*)task_base;
    struct ToriRS_IOItem* item;

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueFileWrite(pass->door, &task->ask, task->file, task->text, task->size);
    TASK_AWAIT_READ(task, &task->ask);

    item = &task->ask.item;
    if( IOITEM_ERROR_CODE(item) != 0 )
        TORIRS_LOG("marked tiles: could not write %s\n", task->file);
    ToriRS_IO_ClearItem(item);

    PT_END(&task->pt);
}

static void
Task_MarkedTilesSave_Free(struct ToriRS_Task* task_base)
{
    struct Task_MarkedTilesSave* task = (struct Task_MarkedTilesSave*)task_base;

    ToriMem_Free(ToriMem_Process(), task->text);
    ToriRS_IO_Drop(&task->ask, task_base->completed);
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable Task_MarkedTilesSave_VTable = {
    .step = Task_MarkedTilesSave_Step,
    .free = Task_MarkedTilesSave_Free,
};

struct ToriRS_Task*
CreateTask_MarkedTilesSave(
    struct RS_MarkedTiles const* marks,
    struct RS_HighlightState const* highlights)
{
    struct Task_MarkedTilesSave* task;

    assert(marks);
    assert(marks->file[0]);
    assert(highlights);
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_MarkedTilesSave_VTable;
    strcpy(task->task.name, "MarkedTilesSave");
    snprintf(task->file, sizeof(task->file), "%s", marks->file);
    RS_MarkedTiles_Encode(highlights, &task->text, &task->size);
    PT_INIT(&task->pt);
    return &task->task;
}
