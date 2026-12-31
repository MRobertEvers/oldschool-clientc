/*
 * The background thread's own module: v3's worker for a browser (platform_web_worker_main.c), with
 * v4's kinds of work (platform/worker_kinds.c). It has a memory of its own, and what it is sent and
 * answers are copies: so it needs no shared memory, and no page that is isolated for it.
 *
 * The native thread sees the makers of vertices that platform/worker.c has set; here they are set
 * once more, before the module is asked for anything.
 */
#include "platform/vertex_makers.h"

/* Links worker/lib_missing_groups.js, which sees to the rest by itself. */
void
worker_asks_the_page(void);

__attribute__((constructor)) static void
set_makers(void)
{
    VertexMakers_InstallAll();
    worker_asks_the_page();
}
