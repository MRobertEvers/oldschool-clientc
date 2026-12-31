#include "platform/mouse_scale.h"

#include "platform/platform_window.h"

#include <assert.h>

#if defined(TORIRS_PLATFORM_ANDROID) || defined(TORIRS_PLATFORM_WEB)

/* There is no SDL here, or it is SDL 2. */
void
MouseScale_Begin(struct PlatformWindow* window)
{
    assert(window);
}

void
MouseScale_End(struct PlatformWindow* window)
{
    assert(window);
}

#else

#include <SDL.h>

static SDL_Renderer*
get_sdl_renderer(struct PlatformWindow* window)
{
    /* An SDL_Window under another name. */
    SDL_Window* const own = (SDL_Window*)PlatformWindow_GLWindow(window);

    return own ? SDL_GetRenderer(own) : NULL; /* OpenGL's has none */
}

void
MouseScale_Begin(struct PlatformWindow* window)
{
    SDL_Renderer* renderer;
    float scale;

    assert(window);
    renderer = get_sdl_renderer(window);
    scale = (float)PlatformWindow_DisplayDensityPercent(window) / 100.0f;
    if( renderer )
        (void)SDL_RenderSetScale(renderer, scale, scale);
}

void
MouseScale_End(struct PlatformWindow* window)
{
    SDL_Renderer* renderer;

    assert(window);
    renderer = get_sdl_renderer(window);
    if( renderer )
        (void)SDL_RenderSetScale(renderer, 1.0f, 1.0f);
}

#endif
