#ifndef DAT1_WEB_FILE_H
#define DAT1_WEB_FILE_H

/*
 * A file of the game server's web port (TORIRS_IOK_WORLD_FILE), kept beside the cache once it
 * was fetched.
 */

#include "io/io_item.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriRS_Task;
struct ToriRS_IOAsk;

struct WebFile
{
    char path[TORIRS_IOITEM_MAX_PATH];
    /* What it is called beside the cache; "": it is not kept. */
    char record[TORIRS_IOITEM_DERIVED_NAME_MAX];
    /* Is this the file? One that is not is not kept, and one kept that is not is fetched. */
    bool (*is_good)(
        struct WebFile const* file,
        uint8_t const* data,
        int size);
    uint32_t crc;

    /* What came, good or not: ToriMem_Net's, whoever has the file frees it. NULL: nothing. */
    uint8_t* data;
    int size;
};

/* `file` stays where it is until the task has ended. */
struct ToriRS_Task*
CreateTask_WebFileLoad(struct WebFile* file);

/* The bytes that `ask` was answered with, the caller's from here on (ToriMem_Net), or NULL.
 * The ask is free again. */
uint8_t*
WebFile_TakeAnswer(
    struct ToriRS_IOAsk* ask,
    int* size);

#endif
