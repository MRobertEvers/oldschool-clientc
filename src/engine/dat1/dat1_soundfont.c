#include "engine/dat1/dat1_soundfont.h"

#include "audio/torirs_font.h"
#include "engine/dat1/dat1_music.h"
#include "engine/dat1/web_file.h"
#include "mem/torirs_mem.h"
#include "task/asyncio.h"

#include <assert.h>
#include <miniz.h>
#include <stdio.h>
#include <string.h>

enum
{
    PART_BYTES = 64 * 1024,
    BYTES_PER_SAMPLE = 2
};

void
Dat1SoundFont_Clear(struct Dat1SoundFont* sf)
{
    ToriMem_Free(ToriMem_Net(), sf->bytes);
    memset(sf, 0, sizeof(*sf));
}

/* Part `part` of the samples, or, -1, the tables. */
static void
name_part(
    struct Dat1SoundFont const* sf,
    int part,
    char name[TORIRS_IOITEM_DERIVED_NAME_MAX])
{
    if( part < 0 )
        snprintf(name, TORIRS_IOITEM_DERIVED_NAME_MAX, "%s.tables", sf->record);
    else
        snprintf(name, TORIRS_IOITEM_DERIVED_NAME_MAX, "%s.%03d", sf->record, part);
}

/* ---- open ---- */

struct Task_SoundFontOpen
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct Dat1SoundFont* sf;
    struct Dat1Music const* music;
    bool fetch;
    struct WebFile file;
};

static enum ToriRS_TaskStep
Task_SoundFontOpen_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_SoundFontOpen* const task = (struct Task_SoundFontOpen*)task_base;
    struct Dat1SoundFont* const sf = task->sf;
    struct Dat1Music const* const music = task->music;
    char name[TORIRS_IOITEM_DERIVED_NAME_MAX];

    PT_BEGIN(&task->pt);

    if( music->font_file[0] )
    {
        ToriRS_IO_QueueFileRead(pass->door, &task->ask, music->font_file);
        TASK_AWAIT_READ(task, &task->ask);
        sf->bytes = WebFile_TakeAnswer(&task->ask, &sf->size);
        if( sf->bytes && ToriRS_Sf2_Open(&sf->font, sf->bytes, sf->size) )
            PT_EXIT(&task->pt);
        Dat1SoundFont_Clear(sf);
    }
    if( !music->font_path[0] )
        PT_EXIT(&task->pt);

    snprintf(
        sf->record,
        sizeof(sf->record),
        "soundfont-%08x",
        (unsigned)mz_crc32(
            MZ_CRC32_INIT, (uint8_t const*)music->font_path, strlen(music->font_path)));
    if( !task->fetch )
    {
        name_part(sf, -1, name);
        ToriRS_IO_QueueDerivedRead(pass->door, &task->ask, name);
        TASK_AWAIT_READ(task, &task->ask);
        sf->bytes = WebFile_TakeAnswer(&task->ask, &sf->size);
        if( sf->bytes && ToriRS_Sf2_OpenTables(&sf->font, sf->bytes, sf->size) )
            PT_EXIT(&task->pt);
        ToriMem_Free(ToriMem_Net(), sf->bytes);
        sf->bytes = NULL;
    }

    snprintf(task->file.path, sizeof(task->file.path), "%s", music->font_path);
    TASK_AWAIT_TASK(task, CreateTask_WebFileLoad(&task->file));
    sf->bytes = task->file.data;
    sf->size = task->file.size;
    task->file.data = NULL;
    sf->is_new = true;
    if( sf->bytes && !ToriRS_Sf2_Open(&sf->font, sf->bytes, sf->size) )
        Dat1SoundFont_Clear(sf);

    PT_END(&task->pt);
}

static void
Task_SoundFontOpen_Free(struct ToriRS_Task* task_base)
{
    struct Task_SoundFontOpen* const task = (struct Task_SoundFontOpen*)task_base;

    ToriRS_IO_Drop(&task->ask, task_base->completed);
    ToriMem_Free(ToriMem_Net(), task->file.data);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_SoundFontOpen_VTable = {
    .step = Task_SoundFontOpen_Step,
    .free = Task_SoundFontOpen_Free,
};

struct ToriRS_Task*
CreateTask_SoundFontOpen(
    struct Dat1SoundFont* sf,
    struct Dat1Music const* music,
    bool fetch)
{
    struct Task_SoundFontOpen* const task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    assert(sf);
    assert(!sf->bytes);
    assert(music);
    task->task.vtable = &Task_SoundFontOpen_VTable;
    strcpy(task->task.name, "SoundFontOpen");
    task->sf = sf;
    task->music = music;
    task->fetch = fetch;
    PT_INIT(&task->pt);
    return &task->task;
}

/* ---- samples ---- */

struct Task_SoundFontSamples
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct Dat1SoundFont* sf;
    struct ToriRS_SoundBank* bank;
    int const* patch_ids;
    int patch_count;
    bool* missed;

    /* The sample that is being read: where it is among the font's bytes, and how much of it
     * is here. */
    int id;
    uint8_t* bytes;
    int from;
    int size;
    int have;
    /* The part read last; -1: none. The next sample is often in it too. */
    int part;
    uint8_t* part_bytes;
    int part_size;
};

/* The sample after number `after` that the entries need and the bank lacks, or -1. */
static int
next_missing(
    struct Task_SoundFontSamples const* task,
    int after)
{
    int next = -1;

    for( int p = 0; p < task->patch_count; p++ )
    {
        struct ToriRS_FontPreset const* const preset =
            ToriRS_SoundBank_FindPatch(task->bank, task->patch_ids[p])->font;

        for( int r = 0; r < preset->region_count; r++ )
        {
            int const id = preset->regions[r].sample_id;

            if( id > after && (next < 0 || id < next) &&
                !ToriRS_SoundBank_FindSample(task->bank, TORIRS_SOUNDBANK_TABLE_FONT, id) )
                next = id;
        }
    }
    return next;
}

static void
begin_sample(struct Task_SoundFontSamples* task)
{
    int count;

    task->from = ToriRS_Sf2_SampleOf(&task->sf->font, task->id, &count) * BYTES_PER_SAMPLE;
    task->size = count * BYTES_PER_SAMPLE;
    task->have = 0;
    task->bytes = ToriMem_Alloc(ToriMem_Assets(), (size_t)task->size);
    assert(task->bytes);
}

/* What the part has of the sample. False: less than it should. */
static bool
take_of_part(struct Task_SoundFontSamples* task)
{
    int const at = task->from + task->have - task->part * PART_BYTES;
    int const left = task->size - task->have;
    int const here = left < PART_BYTES - at ? left : PART_BYTES - at;

    if( task->part_size < at + here )
        return false;
    memcpy(task->bytes + task->have, task->part_bytes + at, (size_t)here);
    task->have += here;
    return true;
}

static enum ToriRS_TaskStep
Task_SoundFontSamples_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_SoundFontSamples* const task = (struct Task_SoundFontSamples*)task_base;
    char name[TORIRS_IOITEM_DERIVED_NAME_MAX];

    PT_BEGIN(&task->pt);

    if( task->sf->font.samples )
    {
        for( int i = 0; i < task->patch_count; i++ )
            ToriRS_Sf2_AddSamples(&task->sf->font, task->bank, task->patch_ids[i]);
        PT_EXIT(&task->pt);
    }
    for( task->id = next_missing(task, -1); task->id >= 0; task->id = next_missing(task, task->id) )
    {
        begin_sample(task);
        while( task->have < task->size )
        {
            if( task->part != (task->from + task->have) / PART_BYTES )
            {
                task->part = (task->from + task->have) / PART_BYTES;
                ToriMem_Free(ToriMem_Net(), task->part_bytes);
                task->part_bytes = NULL;
                name_part(task->sf, task->part, name);
                ToriRS_IO_QueueDerivedRead(pass->door, &task->ask, name);
                TASK_AWAIT_READ(task, &task->ask);
                task->part_bytes = WebFile_TakeAnswer(&task->ask, &task->part_size);
            }
            if( !take_of_part(task) )
            {
                *task->missed = true;
                PT_EXIT(&task->pt);
            }
        }
        ToriRS_Sf2_AddSample(&task->sf->font, task->id, task->bytes, task->bank);
        ToriMem_Free(ToriMem_Assets(), task->bytes);
        task->bytes = NULL;
    }

    PT_END(&task->pt);
}

static void
Task_SoundFontSamples_Free(struct ToriRS_Task* task_base)
{
    struct Task_SoundFontSamples* const task = (struct Task_SoundFontSamples*)task_base;

    ToriRS_IO_Drop(&task->ask, task_base->completed);
    ToriMem_Free(ToriMem_Net(), task->part_bytes);
    ToriMem_Free(ToriMem_Assets(), task->bytes);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_SoundFontSamples_VTable = {
    .step = Task_SoundFontSamples_Step,
    .free = Task_SoundFontSamples_Free,
};

struct ToriRS_Task*
CreateTask_SoundFontSamples(
    struct Dat1SoundFont* sf,
    struct ToriRS_SoundBank* bank,
    int const* patch_ids,
    int patch_count,
    bool* missed)
{
    struct Task_SoundFontSamples* const task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    assert(sf);
    assert(sf->bytes);
    assert(bank);
    assert(patch_ids);
    assert(missed);
    task->task.vtable = &Task_SoundFontSamples_VTable;
    strcpy(task->task.name, "SoundFontSamples");
    task->sf = sf;
    task->bank = bank;
    task->patch_ids = patch_ids;
    task->patch_count = patch_count;
    task->missed = missed;
    task->part = -1;
    PT_INIT(&task->pt);
    return &task->task;
}

/* ---- keep ---- */

struct Task_SoundFontKeep
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct Dat1SoundFont* sf;
    int part;
    uint8_t* tables;
    int tables_size;
};

static enum ToriRS_TaskStep
Task_SoundFontKeep_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_SoundFontKeep* const task = (struct Task_SoundFontKeep*)task_base;
    struct ToriRS_Sf2 const* const font = &task->sf->font;
    int const size = font->sample_count * BYTES_PER_SAMPLE;
    char name[TORIRS_IOITEM_DERIVED_NAME_MAX];
    int written;

    PT_BEGIN(&task->pt);

    /* The tables last: where they are, the parts are. */
    for( task->part = 0; task->part * PART_BYTES < size; task->part++ )
    {
        name_part(task->sf, task->part, name);
        ToriRS_IO_QueueDerivedWrite(
            pass->door,
            &task->ask,
            name,
            (uint8_t*)font->samples + task->part * PART_BYTES,
            size - task->part * PART_BYTES < PART_BYTES ? size - task->part * PART_BYTES
                                                        : PART_BYTES);
        TASK_AWAIT_READ(task, &task->ask);
        written = IOITEM_ERROR_CODE((&task->ask.item)) == 0;
        ToriRS_IO_ClearItem(&task->ask.item);
        /* No place to keep it, or no more of it: it is fetched again next time. */
        if( !written )
            PT_EXIT(&task->pt);
    }
    task->tables_size = ToriRS_Sf2_TablesSize(font);
    task->tables = ToriMem_Alloc(ToriMem_Assets(), (size_t)task->tables_size);
    assert(task->tables);
    ToriRS_Sf2_WriteTables(font, task->tables);
    name_part(task->sf, -1, name);
    ToriRS_IO_QueueDerivedWrite(pass->door, &task->ask, name, task->tables, task->tables_size);
    TASK_AWAIT_READ(task, &task->ask);
    ToriRS_IO_ClearItem(&task->ask.item);

    PT_END(&task->pt);
}

static void
Task_SoundFontKeep_Free(struct ToriRS_Task* task_base)
{
    struct Task_SoundFontKeep* const task = (struct Task_SoundFontKeep*)task_base;

    ToriRS_IO_Drop(&task->ask, task_base->completed);
    ToriMem_Free(ToriMem_Assets(), task->tables);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_SoundFontKeep_VTable = {
    .step = Task_SoundFontKeep_Step,
    .free = Task_SoundFontKeep_Free,
};

struct ToriRS_Task*
CreateTask_SoundFontKeep(struct Dat1SoundFont* sf)
{
    struct Task_SoundFontKeep* const task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    assert(sf);
    assert(sf->is_new);
    assert(sf->font.samples);
    task->task.vtable = &Task_SoundFontKeep_VTable;
    strcpy(task->task.name, "SoundFontKeep");
    task->sf = sf;
    PT_INIT(&task->pt);
    return &task->task;
}
