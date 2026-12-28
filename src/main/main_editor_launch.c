#include "mem/torirs_mem.h"
#include "main/main_internal.h"


/** `tcp://host:port`, `ws://host[:port][/path]` or `wss://...` into
 *  editor_launch.maped_host and *out_port. On the web the URL itself is the socket's
 *  (torirs_host.js hands emscripten a ws(s) URL); here only host and port are
 *  kept, for the label and a native dial. 0 on a malformed URL. */
int
MainEditorLaunch_ParseMapedUrl(
    struct MainHost* host,
    char const* url,
    int* out_port)
{
    assert(host);
    char const* rest;
    size_t host_length;
    int port;
    int default_port;

    if( strncmp(url, "tcp://", 6) == 0 )
    {
        rest = url + 6;
        default_port = 43610; /* TORIRSMAPED_DEFAULT_PORT */
    }
    else if( strncmp(url, "ws://", 5) == 0 )
    {
        rest = url + 5;
        default_port = 43610;
    }
    else if( strncmp(url, "wss://", 6) == 0 )
    {
        rest = url + 6;
        default_port = 443;
    }
    else
        return 0;

    if( rest[0] == '[' )
    {
        char const* close = strchr(rest, ']');
        if( !close )
            return 0;
        host_length = (size_t)(close - rest - 1);
        if( host_length == 0 || host_length >= sizeof(host->editor_launch.maped_host) )
            return 0;
        memcpy(host->editor_launch.maped_host, rest + 1, host_length);
        host->editor_launch.maped_host[host_length] = '\0';
        rest = close + 1;
    }
    else
    {
        host_length = strcspn(rest, ":/");
        if( host_length == 0 || host_length >= sizeof(host->editor_launch.maped_host) )
            return 0;
        memcpy(host->editor_launch.maped_host, rest, host_length);
        host->editor_launch.maped_host[host_length] = '\0';
        rest += host_length;
    }

    port = default_port;
    if( rest[0] == ':' )
    {
        char* end = NULL;
        long value = strtol(rest + 1, &end, 10);
        if( end == rest + 1 || value < 1 || value > 65535 || (*end != '\0' && *end != '/') )
            return 0;
        port = (int)value;
    }
    else if( rest[0] != '\0' && rest[0] != '/' )
        return 0;
    *out_port = port;
    return 1;
}
#if !defined(TORIRS_PLATFORM_WEB)
/**
 * The map editor's layout file (editor/editor_layout.h) read synchronously,
 * before the window exists -- the editor's own read of it rides the IO queue
 * after boot, too late to size the window. Its `window_*` keys are the box
 * the last run ended with (Editor_UiSetWindowBox): the size goes into
 * `*io_w` / `*io_h` and the position into the outputs. @return 1 when the
 * file stated a window, else 0 with every output untouched. TORIRS_EDITOR_LAYOUT=""
 * (the headless harnesses) reads nothing.
 */
int
MainEditorLaunch_LayoutWindow(
    int* io_w,
    int* io_h,
    int* out_x,
    int* out_y)
{
    char const* path = EditorLayout_Path();
    struct EditorLayoutFile* file;
    FILE* f;
    long size;
    char* data;
    int found = 0;

    assert(io_w);
    assert(io_h);
    assert(out_x);
    assert(out_y);
    if( !path )
        return 0;
    f = fopen(path, "rb");
    if( !f )
        return 0;
    if( fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0 || size > (1 << 20) || fseek(f, 0, SEEK_SET) != 0 )
    {
        fclose(f);
        return 0;
    }
    data = ToriMem_Alloc(ToriMem_Process(), (size_t)size);
    assert(data);
    if( fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        ToriMem_Free(ToriMem_Process(), data);
        fclose(f);
        return 0;
    }
    fclose(f);
    /* The file struct is large (every panel's section): off the stack. */
    file = ToriMem_Alloc(ToriMem_Process(), sizeof(*file));
    assert(file);
    if( EditorLayout_Decode(file, data, (int)size) && file->has_window )
    {
        *io_w = file->window_w;
        *io_h = file->window_h;
        *out_x = file->window_x;
        *out_y = file->window_y;
        found = 1;
        TORIRS_LOG("editor: window %dx%d at %d,%d from %s\n", file->window_w, file->window_h, file->window_x,
            file->window_y, path);
    }
    ToriMem_Free(ToriMem_Process(), file);
    ToriMem_Free(ToriMem_Process(), data);
    return found;
}
#endif

