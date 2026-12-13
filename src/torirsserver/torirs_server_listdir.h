#ifndef TORIRS_SERVER_LISTDIR_H
#define TORIRS_SERVER_LISTDIR_H

/*
 * One directory's entries, sorted by name, each saying whether it is a
 * directory -- from the listing itself, not from a stat per entry.
 *
 * Why: the boot's walk of server/scripts for `.constant` files (123k entries,
 * 2.2k folders) stat()ed every entry to ask "folder?". On Windows a stat is a
 * file open: the walk took ~23 s alone and ~70 s with the test table running
 * beside it, on every game-server start. FindFirstFile hands back each
 * entry's attributes with its name (the whole walk: 0.2 s), and readdir's
 * d_type does the same on Linux and macOS. An entry whose type the listing
 * does not say (DT_UNKNOWN, a symlink) is still stat()ed, so a link to a
 * folder is walked as before.
 */

struct ToriRSServer_DirEntry
{
    char name[260];
    int is_dir;
};

/** The entries of `dir` other than "." and "..", sorted by strcmp of name,
 *  in `*out_entries` (free with ToriRSServer_ListDirFree). -1 when `dir`
 *  cannot be opened. */
int
ToriRSServer_ListDir(
    const char* dir,
    struct ToriRSServer_DirEntry** out_entries);

void
ToriRSServer_ListDirFree(struct ToriRSServer_DirEntry* entries);

#endif
