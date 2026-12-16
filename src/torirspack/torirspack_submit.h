/*
 * torirspack submit: the map editor's Submit build of a world's pair, one
 * program, called alike by the editor server (torirsmaped/torirs_maped_build.c)
 * and by `make maped-world-pair` (src/maped/live-editor.mk), so the two cannot
 * drift.
 *
 *   torirspack submit --content <tree> --world <world> --pair-out <dir>
 *       [--pair-previous <dir>] --repo <repository root> --cache-base <dir>
 *       [--session <dir>] [--scripts <dir>] [--sscompile <exe>] [--python <exe>]
 *
 * Steps, each the line `make maped-world-pair` ran before:
 *   1. the world's scripts: sscompile of pack/<world>/script.packsources into
 *      --scripts (default <session>/scripts), against the revision's and the
 *      world roots' names;
 *   2. the world map (tools/worldmap_regen.py: the world's geography files
 *      and its lines in pack/<world>/18_worldmapgeography.pack), under an
 *      --unchanged-stamp in the session folder, which this program checks
 *      itself first (tools/unchanged_stamp.py's format and racy rule): a
 *      Submit that moved nothing it reads starts no python. The pack folder
 *      is hand-kept source: no step writes it but the tools that make a file
 *      the world packs, each writing the world's line itself;
 *   3. `torirspack build --exact` of the pair into --pair-out, following
 *      --pair-previous when it holds a complete pair, in this process, then
 *      the stamp check. A failed build removes --pair-out.
 * The tools are not built here: a Submit runs the session's tools, which
 * `make maped-world-tools` built (under its lock) for the session's first
 * build. A tool that is missing is a refusal in one sentence; one older than
 * a source it is built from is said in one sentence and used.
 */
#ifndef TORIRSPACK_SUBMIT_H
#define TORIRSPACK_SUBMIT_H

/** `torirspack <argv...>` in this process: torirspack_main.c's commands. */
typedef int (*TorirsPack_CommandFn)(int argc, char** argv);

/** Runs `torirspack submit ...` (argv[1] is "submit"); returns the exit
 *  status. `command` runs the build and the stamp check in this process. */
int TorirsPack_Submit(int argc, char** argv, TorirsPack_CommandFn command);

/** `torirspack stamp-unchanged ...`, `torirspack world-args <content> <world>
 *  scripts`, `reads-unchanged` and `compiler-reads` (argv[1]): the halves of
 *  the driver tools/test_unchanged_stamp.py holds to their python twins. */
int TorirsPack_SubmitTool(int argc, char** argv);

/* 1 when sscompile reads `path` (a content-relative or absolute path): a
 * trusted Submit listing it compiles the scripts again. */
int TorirsPack_SubmitCompilerReads(const char* path);

/** 1 when the --unchanged-stamp file at `stamp_path` (tools/unchanged_stamp.py)
 *  was written by a run with exactly `argv` and every input it recorded is as
 *  recorded, none racy. Exposed for the test. */
int TorirsPack_StampUnchanged(const char* stamp_path, int argc, const char* const* argv);

/* The build service's resident script compiler (torirspack_submit.c). */

/** Open it on the service's start (the world's scripts as Submit compiles
 *  them, its state in `scripts`): 1, or 0 when it does not open (the first
 *  Submit then says why). */
int TorirsPack_SubmitCompilerOpen(const char* content, const char* world, const char* scripts,
                                  const char* sscompile, const char* self);

/** Save its state (the service's snapshots). */
void TorirsPack_SubmitCompilerSave(void);

/** Close it, its state saved first when `save`. */
void TorirsPack_SubmitCompilerClose(int save);

#include <stddef.h>
#include <stdint.h>

/** After a resident Submit's compile: 1 with the script ids that moved
 *  (ascending changed, then removed) when it knows them; 0 when every script
 *  may have (an open that compiled, or the child sscompile). Borrowed. */
int TorirsPack_SubmitScriptsMoved(const int32_t** out_ids, int* out_count);

struct DevStore_Writer;
struct DevStore_Delta;

/** The compiler's moved manifest groups (every one the first time, or after
 *  an open) into the generation's index DEVSTORE_SCRIPTS_MANIFEST_INDEX,
 *  each name keeping its parent's id; appended to `delta`'s server groups. 1
 *  (also when there is no compiler), or 0 with why. */
int TorirsPack_SubmitScriptsPublish(struct DevStore_Writer* writer, struct DevStore_Delta* delta, char* why,
                                    size_t why_size);

#endif
