/*
 * The GPU buffers that a browser's WebGL 2 makes for a map (platform/web/es3_context_webgl.c), on a
 * GPU of this test's own, with a clock: glGetError waits until all is done that was sent before, as
 * it does in a browser. So the page's thread may not ask for each buffer, and has to ask before the
 * first picture that shows one.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- what the file under test sees of v3's OpenGL ES 3 and of the page ---- */
#define TRSPK_ES3_CORE_H
#define PLATFORM_WEB_TELEMETRY_H
typedef unsigned int GLuint;
typedef long GLsizeiptr;
enum
{
    GL_ARRAY_BUFFER = 0x8892,
    GL_STATIC_DRAW = 0x88E4
};
struct TRSPK_Renderer_ES3
{
    void* gl_context;
    uint32_t vertex_size;
    struct
    {
        struct
        {
            uint32_t (*buffer_create)(
                void* ctx,
                uint32_t vertices,
                bool zone);
        } backend;
    } bake;
};
static void
glGenBuffers(
    int count,
    GLuint* out);
static void
glBufferData(
    int target,
    GLsizeiptr size,
    void const* data,
    int usage);
static void
es3_bind_array_buffer(
    struct TRSPK_Renderer_ES3* renderer,
    GLuint buffer);
static bool
es3_check_error(char const* where);
static void
ToriPlatformWeb_Telemetry(
    char const* kind,
    char const* fmt,
    char const* json);
#include "platform/web/es3_context_webgl.c"

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )

/* ---- the GPU ---- */

enum
{
    BUFFER_US = 200, /* what its process takes for one */
    VERTEX_BYTES = 16
};
static uint64_t g_now;
static uint64_t g_gpu_idle_at; /* when all that it was sent is done */
static uint64_t g_gpu_room;    /* in bytes */
static bool g_gpu_error;
static GLuint g_last_buffer;
static GLuint g_bound;
static int g_questions; /* glGetError */
static int g_checked_buffers;
static int g_refusals_told;

static void
glGenBuffers(
    int count,
    GLuint* out)
{
    CHECK(count == 1);
    *out = ++g_last_buffer;
}

static void
es3_bind_array_buffer(
    struct TRSPK_Renderer_ES3* renderer,
    GLuint buffer)
{
    (void)renderer;
    g_bound = buffer;
}

static void
glBufferData(
    int target,
    GLsizeiptr size,
    void const* data,
    int usage)
{
    CHECK(target == GL_ARRAY_BUFFER && usage == GL_STATIC_DRAW && !data);
    CHECK(g_bound == g_last_buffer);
    if( g_gpu_room < (uint64_t)size )
        g_gpu_error = true;
    else
        g_gpu_room -= (uint64_t)size;
    g_gpu_idle_at = (g_gpu_idle_at > g_now ? g_gpu_idle_at : g_now) + BUFFER_US;
}

static bool
es3_check_error(char const* where)
{
    bool const was_error = g_gpu_error;

    (void)where;
    g_questions++;
    g_gpu_error = false;
    if( g_now < g_gpu_idle_at )
        g_now = g_gpu_idle_at;
    return !was_error;
}

/* As v3's: it asks at once. */
static uint32_t
make_checked_buffer(
    void* ctx,
    uint32_t vertices,
    bool zone)
{
    (void)zone;
    (void)vertices;
    CHECK(ctx);
    g_checked_buffers++;
    return ++g_last_buffer;
}

static void
ToriPlatformWeb_Telemetry(
    char const* kind,
    char const* fmt,
    char const* json)
{
    CHECK(strcmp(fmt, "%s") == 0);
    /* screen.js listens for this. */
    g_refusals_told += strcmp(kind, "gpu_world_alloc") == 0 && strstr(json, "\"ok\":0");
}

int
BrowserPage_ReadGpuName(
    char* out,
    int size)
{
    (void)out;
    (void)size;
    return 0;
}

/* ---- */

static struct TRSPK_Renderer_ES3 g_es3;

static struct Es3Context*
begin(uint64_t room)
{
    g_es3 = (struct TRSPK_Renderer_ES3){ .gl_context = &g_es3, .vertex_size = VERTEX_BYTES };
    g_es3.bake.backend.buffer_create = make_checked_buffer;
    g_now = 1000000;
    g_gpu_idle_at = 0;
    g_gpu_room = room;
    g_gpu_error = false;
    g_questions = 0;
    g_checked_buffers = 0;
    g_refusals_told = 0;
    return Es3Context_New(&g_es3);
}

static uint32_t
make_buffer(
    uint32_t vertices,
    bool zone)
{
    return g_es3.bake.backend.buffer_create(&g_es3, vertices, zone);
}

static void
test_nobody_waits_for_a_buffer(void)
{
    struct Es3Context* const c = begin(UINT64_MAX);
    uint64_t const from = g_now;

    for( int i = 0; i < 40; i++ )
        CHECK(make_buffer(1000, true) == g_last_buffer);
    CHECK(g_now == from && "the page's thread waits for the GPU");
    CHECK(g_questions == 0);
    /* The rest of the frame: the GPU does them meanwhile. */
    g_now += 10000;
    CHECK(Es3Context_CheckNewBuffers(c));
    CHECK(g_now == from + 10000);
    CHECK(g_questions == 1);
    /* A picture with no new one asks nothing. */
    CHECK(Es3Context_CheckNewBuffers(c));
    CHECK(g_questions == 1);
    CHECK(g_refusals_told == 0);
    Es3Context_Free(c);
    OK("40 buffers in a frame: one question, before the next picture, and nobody waits");
}

static void
test_a_refused_buffer_is_never_drawn(void)
{
    struct Es3Context* const c = begin(3 * 1000 * VERTEX_BYTES);

    for( int i = 0; i < 4; i++ )
        (void)make_buffer(1000, true);
    CHECK(g_refusals_told == 0);
    CHECK(!Es3Context_CheckNewBuffers(c) && "a picture of buffers that are not there");
    CHECK(g_refusals_told == 1);
    Es3Context_Free(c);
    OK("the GPU has no room: no picture, and the page is told once");
}

/* Those that v3 writes into again and again. */
static void
test_the_others_are_v3s(void)
{
    struct Es3Context* const c = begin(UINT64_MAX);

    CHECK(make_buffer(1000, false) > 0);
    CHECK(g_checked_buffers == 1);
    /* Without a context there is none. */
    g_es3.gl_context = NULL;
    CHECK(make_buffer(1000, true) == 0);
    CHECK(Es3Context_CheckNewBuffers(c));
    CHECK(g_questions == 0);
    Es3Context_Free(c);
    OK("v3 makes the others, and asks after each");
}

int
main(void)
{
    ToriMem_Init();
    ToriMem_RendererBegin();
    test_nobody_waits_for_a_buffer();
    test_a_refused_buffer_is_never_drawn();
    test_the_others_are_v3s();
    ToriMem_RendererEnd();
    return 0;
}
