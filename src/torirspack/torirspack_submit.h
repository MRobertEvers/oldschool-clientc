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
 *   1. the world's scripts: sscompile of pack/<world>/scripts.sources into
 *      --scripts (default <session>/scripts), against the revision's and the
 *      world roots' names;
 *   2. the world map's regeneration (tools/worldmap_regen.py), and
 *   3. the pack folder's (tools/pack_revconfig_init.py): each under an
 *      --unchanged-stamp in the session folder, which this program checks
 *      itself first (tools/unchanged_stamp.py's format and racy rule): a
 *      Submit that moved nothing either reads starts no python;
 *   4. `torirspack build --exact` of the pair into --pair-out, following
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

/** `torirspack stamp-unchanged ...` and `torirspack world-args ...` (argv[1]):
 *  the two halves of the driver tools/test_unchanged_stamp.py holds to their
 *  python twins. */
int TorirsPack_SubmitTool(int argc, char** argv);

/** 1 when the --unchanged-stamp file at `stamp_path` (tools/unchanged_stamp.py)
 *  was written by a run with exactly `argv` and every input it recorded is as
 *  recorded, none racy. Exposed for the test. */
int TorirsPack_StampUnchanged(const char* stamp_path, int argc, const char* const* argv);

#endif
