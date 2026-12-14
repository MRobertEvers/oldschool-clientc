/*
 * Unity build for TRSPK core (CPU-side retained-mode helpers).
 * opengl3/opengl3_sdlgl.c is compiled separately (needs SDL + GL headers).
 */
#include "trspk_alloc.c"
#include "core/trspk_atlas.c"
#include "core/trspk_batch16.c"
#include "core/trspk_batch32.c"
#include "core/trspk_core_math.c"
#include "core/trspk_drawrangeex.c"
#include "core/trspk_element_mask.c"
#include "core/trspk_drawrangelist.c"
#include "core/trspk_ibo.c"
#include "core/trspk_modelarena.c"
#include "core/trspk_order_sort.c"
#include "core/trspk_pose.c"
#include "core/trspk_triangles.c"
#include "core/trspk_vbo.c"
#include "core/trspk_vbochain16.c"
#include "core/trspk_world_build.c"
#include "core/trspk_zone.c"
#include "core/trspk_bake.c"
