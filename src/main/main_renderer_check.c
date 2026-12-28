#include "main/main_renderer_check.h"

#include "game/rs_cs2_host.h"
#include "game/rs_prefs.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_renderer_soft3d_check.h"
#include "platform/platform_window.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    /* The software renderers' own size: the fixed frame. */
    CHECK_WIDTH = 765,
    CHECK_HEIGHT = 503,
    CHECK_MS = 1500,
    /* What MainRenderer_SavedPick reads at most. */
    PREFS_BYTES_MAX = 64 * 1024
};

static char const*
renderer_name(enum ToriRS_RendererKind kind)
{
    /* As the web page's device check has them (torirs_devicecheck.js). */
    return kind == TORIRS_RENDERER_KIND_SOFTWARE         ? "Software"
           : kind == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH ? "Software (z-buffer)"
                                                         : "Software (RS z-buffer)";
}

/* Keep `stored` in the preferences file. 1 when written. */
static int
save(int stored)
{
    char const* const path = RS_Prefs_Path();
    struct RS_Prefs* prefs;
    char* data;
    void* bytes = NULL;
    int size = 0;
    int ok;
    FILE* file;

    assert(stored >= RS_CS2_RENDERER_LAUNCH_DEFAULT);
    assert(stored <= RS_CS2_RENDERER_MAX);
    if( !path )
        return 0;
    data = ToriMem_Alloc(ToriMem_Process(), PREFS_BYTES_MAX);
    assert(data);
    prefs = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*prefs));
    assert(prefs);
    /* No file is a first launch: the defaults, and this one choice. */
    file = fopen(path, "rb");
    if( file )
    {
        size = (int)fread(data, 1, PREFS_BYTES_MAX, file);
        fclose(file);
    }
    RS_Prefs_Decode(prefs, data, size);
    prefs->options[RS_CS2_OPTION_DEVICE][RS_CS2_DEVICEOPTION_RENDERER] = stored;
    ok = RS_Prefs_Encode(prefs, &bytes, &size);
    assert(ok);
    file = fopen(path, "wb");
    if( file )
    {
        ok = fwrite(bytes, 1, (size_t)size, file) == (size_t)size;
        ok = fclose(file) == 0 && ok;
    }
    else
        ok = 0;
    ToriMem_Free(ToriMem_Process(), bytes);
    ToriMem_Free(ToriMem_Process(), prefs);
    ToriMem_Free(ToriMem_Process(), data);
    return ok;
}

/* Keep the best of a check, or with no `out` the platform's default. ToriMem starts and
 * ends here as main() has it: on Android a client starts after this, in the same
 * process, and must find ToriMem as it would after another client. */
static int
check_and_save(struct ToriPlatform_Soft3D_CheckResult* out)
{
    int stored = RS_CS2_RENDERER_LAUNCH_DEFAULT;
    int saved;

    ToriMem_Init();
    ToriMem_InstallAll();
    if( out )
    {
        ToriPlatform_Soft3D_Check(CHECK_WIDTH, CHECK_HEIGHT, CHECK_MS, PlatformWindow_TicksUs, out);
        stored = (int)out->best + 1;
    }
    saved = save(stored);
    ToriMem_Shutdown();
    return saved;
}

int
MainRendererCheck_Run(struct ToriPlatform_Soft3D_CheckResult* out)
{
    assert(out);
    return check_and_save(out);
}

int
MainRendererCheck_Forget(void)
{
    return check_and_save(NULL);
}

int
MainRendererCheck_Asked(
    int argc,
    char* const* argv)
{
    assert(argv);
    for( int i = 1; i < argc; i++ )
        if( strcmp(argv[i], "--renderer-check") == 0 )
            return 1;
    return 0;
}

int
MainRendererCheck_Command(void)
{
    struct ToriPlatform_Soft3D_CheckResult result;
    char const* const path = RS_Prefs_Path();
    int const saved = MainRendererCheck_Run(&result);

    for( int i = 0; i < result.count; i++ )
        printf(
            "%-24s %7.2f ms a frame  %5.0f fps%s\n", renderer_name(result.times[i].kind),
            result.times[i].frame_us / 1000.0, 1e6 / (result.times[i].frame_us + 0.5),
            result.times[i].kind == result.best ? "  <- best" : "");
    if( saved )
        printf("saved: %s, in %s\n", renderer_name(result.best), path);
    else if( path )
        printf("could not write %s: nothing saved\n", path);
    else
        printf("nothing saved (TORIRS_PREFS is empty)\n");
    return saved || !path ? 0 : 1;
}
