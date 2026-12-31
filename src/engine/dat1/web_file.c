#include "engine/dat1/web_file.h"

#include "mem/torirs_mem.h"
#include "task/asyncio.h"

#include <assert.h>
#include <string.h>

struct Task_WebFileLoad
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct WebFile* file;
};

uint8_t*
WebFile_TakeAnswer(
    struct ToriRS_IOAsk* ask,
    int* size)
{
    struct ToriRS_IOItem* const item = &ask->item;
    uint8_t* data = NULL;

    assert(size);
    *size = 0;
    if( item->error_code == 0 && item->data )
    {
        data = item->data;
        *size = item->data_size;
        item->data = NULL;
    }
    ToriRS_IO_ClearItem(item);
    return data;
}

static enum ToriRS_TaskStep
Task_WebFileLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_WebFileLoad* const task = (struct Task_WebFileLoad*)task_base;
    struct WebFile* const file = task->file;

    PT_BEGIN(&task->pt);

    if( file->record[0] )
    {
        ToriRS_IO_QueueDerivedRead(pass->door, &task->ask, file->record);
        TASK_AWAIT_READ(task, &task->ask);
        file->data = WebFile_TakeAnswer(&task->ask, &file->size);
        if( file->data && file->is_good(file, file->data, file->size) )
            PT_EXIT(&task->pt);
        ToriMem_Free(ToriMem_Net(), file->data);
        file->data = NULL;
    }

    ToriRS_IO_QueueWorldFile(pass->door, &task->ask, file->path);
    TASK_AWAIT_READ(task, &task->ask);
    file->data = WebFile_TakeAnswer(&task->ask, &file->size);
    if( !file->data || !file->record[0] || !file->is_good(file, file->data, file->size) )
        PT_EXIT(&task->pt);

    ToriRS_IO_QueueDerivedWrite(pass->door, &task->ask, file->record, file->data, file->size);
    TASK_AWAIT_READ(task, &task->ask);
    /* Not written: it is fetched again next time. */
    ToriRS_IO_ClearItem(&task->ask.item);

    PT_END(&task->pt);
}

static void
Task_WebFileLoad_Free(struct ToriRS_Task* task_base)
{
    ToriRS_IO_Drop(&((struct Task_WebFileLoad*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_WebFileLoad_VTable = {
    .step = Task_WebFileLoad_Step,
    .free = Task_WebFileLoad_Free,
};

struct ToriRS_Task*
CreateTask_WebFileLoad(struct WebFile* file)
{
    struct Task_WebFileLoad* const task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    assert(file);
    assert(!file->data);
    assert(!file->record[0] || file->is_good);
    task->task.vtable = &Task_WebFileLoad_VTable;
    strcpy(task->task.name, "WebFileLoad");
    task->file = file;
    PT_INIT(&task->pt);
    return &task->task;
}
