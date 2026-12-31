#ifndef SRC_MAIN_MAIN_RENDERER_CHECK_H
#define SRC_MAIN_MAIN_RENDERER_CHECK_H

/*
 * The launchers' speed check: time the software renderers
 * (platform_renderer_soft3d_check.h) and keep the best as the player's renderer.
 *
 * It is kept where Client Settings keeps the player's pick, device option 36 of the
 * preferences file, so the settings page shows it, the next launch starts with it and
 * a renderer flag still outranks it (renderer_launch.h). Not beside a running client,
 * which writes that file with what it holds.
 *
 *   desktop   `torirs --renderer-check`, which `./launch perfcheck` runs
 *   Android   RendererCheck.java, a button on the launcher (platform_android_jni.c)
 *   browser   has a check of its own before the client loads (torirs_devicecheck.js)
 */

struct ToriPlatform_Soft3D_CheckResult;

/** `--renderer-check` is among the arguments. */
int
MainRendererCheck_Asked(
    int argc,
    char* const* argv);

/** Check, save, and say so on stdout. The process's exit code. */
int
MainRendererCheck_Command(void);

/** Check and save. 1 when the best was saved, 0 when there is nowhere to
 *  (TORIRS_PREFS empty) or the file would not be written. Starts ToriMem and shuts it
 *  down, so neither this nor Forget may run while a client does. */
int
MainRendererCheck_Run(struct ToriPlatform_Soft3D_CheckResult* out);

/** Back to the platform's default renderer. Everything else in the preferences file
 *  stands. 1 when written. */
int
MainRendererCheck_Forget(void);

#endif
