#ifndef RSCACHE_TREEHOME_H
#define RSCACHE_TREEHOME_H

/*
 * Where a file of the content tree goes, for a person to find it: the C twin
 * of tools/content_layout.py. The owner's layout (2026-12-15), area then world:
 *
 *     scripts/<feature path>/<world>/<file>     a feature's server scripts,
 *                                               constants, spawns and records
 *                                               of one world, together
 *     scripts/_unpack/<rev>/all.<type>          `cachepack unpack`'s working
 *                                               dump (never committed, named by
 *                                               no list)
 *     clientscripts/<world>/<name>.cs2          clientscripts
 *     selftest/<world>/...                      the selftest ledgers
 *     build/scripts/<world>/, build/serverpack/ build outputs, ignored
 *
 * A path means nothing to the packer, the compiler or the servers: each
 * world's pack/<world>/<kind>.packsources names every file it builds. These are the
 * ONE place C code that must CHOOSE a path for a new file takes it from; an
 * existing file is found by following the world's lists, never by asking here.
 *
 * Every function writes a path relative to the content root into `out`
 * (`cap` bytes, NUL included) and returns `out`. A NULL, empty or malformed
 * argument, and a result that does not fit, are contract violations: each is
 * its own assert. 3rd/rscache/test/treehome_cases.tsv holds this file and
 * tools/content_layout.py to one table (test_treehome.c,
 * tools/test_content_layout.py).
 */

#include <stdbool.h>
#include <stddef.h>

#define RSCACHE_TREE_SCRIPTS "scripts"
#define RSCACHE_TREE_CLIENTSCRIPTS "clientscripts"
#define RSCACHE_TREE_EVIDENCE "selftest"
#define RSCACHE_TREE_UNPACK "_unpack"
#define RSCACHE_TREE_BUILD_SCRIPTS "build/scripts"
#define RSCACHE_TREE_BUILD_SERVERPACK "build/serverpack"

/**
 * The folder of one world's files of a feature: "scripts/<feature>/<world>".
 * `feature` is a path (`areas/area_lumbridge`): not empty, no leading or
 * trailing '/'. `world` is one folder name: not empty, no '/'.
 * content_layout.folder().
 */
const char*
RSCache_TreeFolder(
    const char* feature,
    const char* world,
    char* out,
    size_t cap);

/**
 * The path of file `name` (which may name a subfolder: `player/gear/x.dbrow`;
 * not empty, no leading '/') of a feature in a world:
 * "scripts/<feature>/<world>/<name>". content_layout.home().
 */
const char*
RSCache_TreeHome(
    const char* feature,
    const char* world,
    const char* name,
    char* out,
    size_t cap);

/**
 * RSCache_TreeHome undone. `worlds` are the tree's worlds (`world_count` of
 * them; the folders of pack/): the first folder after "scripts/<one or more
 * feature folders>/" named for one ends the feature path. Returns true and
 * fills the three outputs, or false (outputs untouched) for a path that is not
 * a feature's: not under scripts/, under scripts/_unpack/, or with no world
 * folder followed by a file. content_layout.split().
 */
bool
RSCache_TreeSplit(
    const char* path,
    const char* const* worlds,
    int world_count,
    char* feature,
    size_t feature_cap,
    char* world,
    size_t world_cap,
    char* name,
    size_t name_cap);

/** "scripts/_unpack/<rev>": the working dump of a revision's cache.
 *  `rev` is one folder name. content_layout.unpack_dir(). */
const char*
RSCache_TreeUnpackDir(
    const char* rev,
    char* out,
    size_t cap);

/** "clientscripts/<world>/<name>". `name` as for RSCache_TreeHome.
 *  content_layout.clientscript(). */
const char*
RSCache_TreeClientscript(
    const char* world,
    const char* name,
    char* out,
    size_t cap);

/** "build/scripts/<world>": sscompile's output for a world (script.dat,
 *  scripts.pack, its state). content_layout.build_scripts(). */
const char*
RSCache_TreeBuildScripts(
    const char* world,
    char* out,
    size_t cap);

/** "selftest/<world>": a world's selftest ledgers. content_layout.evidence(). */
const char*
RSCache_TreeEvidence(
    const char* world,
    char* out,
    size_t cap);

/** "build/serverpack": the server pack's place (cachepack's default server
 *  output, the server's default reader), from the content root.
 *  content_layout.server_pack(). */
const char*
RSCache_TreeServerPack(void);

/** True for a path inside a revision's working dump ("scripts/_unpack/<rev>/...").
 *  content_layout.is_dump(). */
bool
RSCache_TreeIsDump(const char* path);

#endif
