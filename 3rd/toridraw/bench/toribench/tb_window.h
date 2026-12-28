#ifndef TORIBENCH_WINDOW_H
#define TORIBENCH_WINDOW_H

#include "tb_suite.h"

/** The SDL viewer. Returns the process's exit code. */
int
tb_window_run(const struct TbLanes* lanes, const struct TbOptions* options);

/** Draw one picture to a BMP, without a window: `pipeline` is a name from
 *  --list, or "kernels" for the map of which class drew each pixel. */
int
tb_shot(const struct TbLanes* lanes, int scene, int camera, const char* pipeline, const char* path);

#endif
