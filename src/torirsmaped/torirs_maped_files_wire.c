/*
 * FILE_LIST / FILE_READ (torirs_maped_files.h): the session's content tree,
 * read only, for a window without a tree of its own. Compiled into
 * torirs_maped.c (#included last, as the links' wire half is).
 */

#include "torirs_maped_files.h"

#include <dirent.h>

static void
files_answer_list_refused(
    struct ToriRSMapEdSession* session,
    enum EditorHost_Status status,
    const char* rel)
{
    struct ToriRSMapEdBuf out;
    memset(&out, 0, sizeof(out));
    ToriRSMapEd_PutU32(&out, (uint32_t)status);
    ToriRSMapEd_PutString(&out, rel);
    ToriRSMapEd_PutU32(&out, 0);
    ToriRSMapEd_PutU32(&out, 0);
    send_buf(session, TORIRSMAPED_FACT_FILE_LIST, &out);
    ToriRSMapEd_BufFree(&out);
}

static void
handle_file_list(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    struct ToriRSMapEdBuf rows;
    struct ToriRSMapEdBuf out;
    char rel[1024];
    char path[2048];
    char why[256];
    uint32_t max;
    uint32_t count = 0;
    uint32_t truncated = 0;
    int resolved;
    DIR* dir;
    struct dirent* entry;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    ToriRSMapEd_GetString(&reader, rel, sizeof(rel));
    max = ToriRSMapEd_GetU32(&reader);
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        session->alive = 0;
        return;
    }
    if( max == 0 || max > TORIRSMAPED_FILES_LIST_MAX )
        max = TORIRSMAPED_FILES_LIST_MAX;
    resolved = ToriRSMapEd_FilesResolve(maped->content_dir, rel, 1, path, sizeof(path), why, sizeof(why));
    if( resolved <= 0 )
    {
        files_answer_list_refused(session, resolved < 0 ? EDITOR_HOST_ABSENT : EDITOR_HOST_REFUSED, rel);
        return;
    }
    dir = opendir(path);
    if( !dir )
    {
        files_answer_list_refused(session, EDITOR_HOST_ABSENT, rel);
        return;
    }
    memset(&rows, 0, sizeof(rows));
    while( (entry = readdir(dir)) != NULL )
    {
        char child[2304];
        struct stat info;
        if( entry->d_name[0] == '.' && (entry->d_name[1] == '\0' || (entry->d_name[1] == '.' && !entry->d_name[2])) )
            continue;
        if( count == max )
        {
            truncated = 1;
            break;
        }
        snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        if( stat(child, &info) != 0 )
            continue;
        ToriRSMapEd_PutString(&rows, entry->d_name);
        ToriRSMapEd_PutU32(&rows, S_ISDIR(info.st_mode) ? 1u : 0u);
        ToriRSMapEd_PutU32(&rows, (uint32_t)info.st_size);
        count++;
    }
    closedir(dir);
    memset(&out, 0, sizeof(out));
    ToriRSMapEd_PutU32(&out, EDITOR_HOST_OK);
    ToriRSMapEd_PutString(&out, rel);
    ToriRSMapEd_PutU32(&out, truncated);
    ToriRSMapEd_PutU32(&out, count);
    if( ToriRSMapEd_BufAvailable(&rows) > 0 )
        ToriRSMapEd_BufWrite(&out, ToriRSMapEd_BufPeek(&rows), ToriRSMapEd_BufAvailable(&rows));
    send_buf(session, TORIRSMAPED_FACT_FILE_LIST, &out);
    ToriRSMapEd_BufFree(&out);
    ToriRSMapEd_BufFree(&rows);
}

static void
handle_file_read(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    struct ToriRSMapEdBuf out;
    char rel[1024];
    char path[2048];
    char why[256];
    uint32_t offset;
    uint32_t want;
    uint32_t total = 0;
    uint32_t got = 0;
    uint8_t* data = NULL;
    enum EditorHost_Status status = EDITOR_HOST_OK;
    int resolved;
    FILE* file = NULL;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    ToriRSMapEd_GetString(&reader, rel, sizeof(rel));
    offset = ToriRSMapEd_GetU32(&reader);
    want = ToriRSMapEd_GetU32(&reader);
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        session->alive = 0;
        return;
    }
    if( want == 0 || want > TORIRSMAPED_FILES_READ_MAX )
        want = TORIRSMAPED_FILES_READ_MAX;
    resolved = ToriRSMapEd_FilesResolve(maped->content_dir, rel, 1, path, sizeof(path), why, sizeof(why));
    if( resolved <= 0 || !rel[0] )
        status = resolved < 0 ? EDITOR_HOST_ABSENT : EDITOR_HOST_REFUSED;
    else if( !(file = fopen(path, "rb")) )
        status = EDITOR_HOST_ABSENT; /* a folder, or gone since */
    else
    {
        uint8_t head[4096];
        size_t const head_got = fread(head, 1, sizeof(head), file);
        long size;
        fseek(file, 0, SEEK_END);
        size = ftell(file);
        total = size > 0 ? (uint32_t)size : 0;
        if( memchr(head, 0, head_got) && total > TORIRSMAPED_FILES_BINARY_MAX )
            status = EDITOR_HOST_REFUSED; /* a blob is not for the wire */
        else if( offset < total )
        {
            got = total - offset < want ? total - offset : want;
            data = ToriMem_Alloc(ToriMem_Editor(), got ? got : 1);
            assert(data);
            fseek(file, (long)offset, SEEK_SET);
            if( fread(data, 1, got, file) != got )
            {
                status = EDITOR_HOST_IO_ERROR;
                got = 0;
            }
        }
        fclose(file);
    }
    memset(&out, 0, sizeof(out));
    ToriRSMapEd_PutU32(&out, (uint32_t)status);
    ToriRSMapEd_PutString(&out, rel);
    ToriRSMapEd_PutU32(&out, total);
    ToriRSMapEd_PutU32(&out, offset);
    ToriRSMapEd_PutU32(&out, got);
    if( got > 0 )
        ToriRSMapEd_BufWrite(&out, data, (int)got);
    send_buf(session, TORIRSMAPED_FACT_FILE_READ, &out);
    ToriRSMapEd_BufFree(&out);
    ToriMem_Free(ToriMem_Editor(), data);
}
