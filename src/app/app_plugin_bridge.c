/*
 * The plugin host's view of the engine. The body is
 * plugin/torirs_plugin_bridge.u.c, which the plugin-engine owner edits.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "engine/world_builder/scenery_element.h"

/* The bridge counts its own hot paths and mirrors one Porcelain constant, and
 * it is a translation unit of its own now rather than a fragment of app.c, so
 * it needs both headers itself. */
#include "plugin/porcelain/torirs_porcelain.h"

#include "mem/torirs_mem.h"
#include "app/app_device_lock.h"
#include "plugin/torirs_plugin_bridge.u.c"

void
app_plugin_test_tile_mark(struct App* app)
{
    static int resolved;
    static int on;
    static int x;
    static int z;
    static int level;

    assert(app);
    if( !resolved )
    {
        char const* value = getenv("TORIRS_TEST_TILE_MARK");
        resolved = 1;
        on = value && sscanf(value, "%d,%d,%d", &x, &z, &level) >= 2;
        if( on )
            TORIRS_REPORT("plugin: TORIRS_TEST_TILE_MARK stages an in-scene marker on %d,%d level %d\n", x, z, level);
    }
    if( !on || !app->world )
        return;
    /* The 2D path stages through the plugins' marker stage, which exists only
     * when plugins run; the world-overlay path needs nothing. */
    if( !app->tile_marks && !app->render_mode.renderer_world_overlay )
        return;
    (void)app_plugin_draw_tile(app, x, z, level, 0xFFD000u, 2, 0x00C0FFu, 110, TORIRS_TILE_IN_SCENE);
}
