#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_FILES_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_FILES_H

/*
 * Read-only access to the session's content tree over the editor wire, for a
 * window that has no tree of its own (the web; a server on another machine):
 * list a folder, read a file, both addressed RELATIVE to the content root the
 * server serves.
 *
 *   FILE_LIST (110)  string rel ("" = the root), u32 max entries
 *       -> FACT_FILE_LIST (230) u32 status, string rel, u32 truncated,
 *                               u32 count, count * (string name, u32 is_dir,
 *                               u32 size)
 *   FILE_READ (111)  string rel, u32 offset, u32 max bytes
 *       -> FACT_FILE_READ (231) u32 status, string rel, u32 total size,
 *                               u32 offset, u32 length, length bytes
 *
 * Only to a server with TORIRSMAPED_CAP_FILES. The path rule
 * (ToriRSMapEd_FilesResolve): a relative path of '/'-separated names -- no
 * absolute path, no drive letter, no "." or ".." component, no backslash, no
 * empty name -- resolved through every link (realpath; on Windows the final
 * path of the opened handle, so a junction counts) and refused unless the
 * result is the content root or under it. Nothing is ever written. A read
 * answers at most TORIRSMAPED_FILES_READ_MAX bytes from `offset` (ask again
 * from offset + length for more); a file that holds a NUL in its first 4 KiB
 * and is larger than TORIRSMAPED_FILES_BINARY_MAX is refused (a cache blob is
 * not for the wire). Statuses: OK, ABSENT (no such file or folder), REFUSED
 * (outside the root, a bad path, a blob), IO_ERROR.
 */

#include <stddef.h>
#include <stdint.h>

enum
{
    TORIRSMAPED_REQ_FILE_LIST = 110,
    TORIRSMAPED_REQ_FILE_READ = 111,
    TORIRSMAPED_FACT_FILE_LIST = 230,
    TORIRSMAPED_FACT_FILE_READ = 231,
};

/** Bytes one FILE_READ answers at most. */
#define TORIRSMAPED_FILES_READ_MAX (256u * 1024u)
/** A binary file (a NUL in its first 4 KiB) larger than this is refused. */
#define TORIRSMAPED_FILES_BINARY_MAX (4u * 1024u * 1024u)
/** Entries one FILE_LIST answers at most. */
#define TORIRSMAPED_FILES_LIST_MAX 4096u

/**
 * `rel` under `content_root`, resolved, into `out`: 1 when it is the root or
 * under it (and exists, when `must_exist`), else 0 with `why` saying which
 * rule refused it. Pure apart from the file system's links.
 */
int
ToriRSMapEd_FilesResolve(
    const char* content_root,
    const char* rel,
    int must_exist,
    char* out,
    size_t out_size,
    char* why,
    size_t why_size);

/** 1 when `rel` is a well-formed relative path by the rule above (no file
 *  system access). */
int
ToriRSMapEd_FilesRelOk(const char* rel);

#endif
