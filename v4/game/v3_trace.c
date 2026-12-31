/* Here only because v3's bridge (engine/uitree_scene_bridge.c) names this symbol of the App: is
 * TORIRS_TEX_TRACE on? In a file of its own, so that the linker takes it only where nobody else
 * defines it (two tests do). */
int
app_tex_trace_enabled(void);

int
app_tex_trace_enabled(void)
{
    return 0;
}
