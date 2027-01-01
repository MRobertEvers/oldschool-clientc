/*
 * A test's hand on the mouse and the keys: it gives a hidden client the SDL events that a person's
 * mouse and keyboard make, so that they take the whole way in, through the window. (The agent port
 * puts its own behind the window, on the command bus: v4/platform/agent_port.h.)
 *
 * It is a library that is loaded with the client and knows nothing of it. v4/tools/play_hand.py
 * builds it, starts the client with it and speaks to it, over a port of 127.0.0.1 whose number it
 * writes into the file WINDOW_HAND_PORT_FILE. One line each, in the window's points; each is
 * answered with one line when it is done:
 *
 *     move X Y
 *     down BUTTON X Y        1 left, 2 middle, 3 right
 *     up BUTTON X Y
 *     wheel X Y NOTCHES
 *     leave                  the pointer leaves the window
 *     press MODS NAME        SDL_Keymod's bits, and SDL's name of the key
 *     release MODS NAME
 *     text CHARACTER         its number. Lost where the client does not ask SDL for text
 *     wait MILLISECONDS
 *     size                   answers with the window's width and height
 */
#if !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* RTLD_NOLOAD, on Linux */
#endif
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <SDL.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

static int g_x;
static int g_y;

/* SDL has seen no mouse, and a wheel is turned where that says it is. */
static Uint32
get_mouse_state(
    int* x,
    int* y)
{
    if( x )
        *x = g_x;
    if( y )
        *y = g_y;
    return 0;
}

#if defined(__APPLE__)
__attribute__((used, section("__DATA,__interpose"))) static struct
{
    void const* by;
    void const* of;
} const k_mouse_state = { (void const*)get_mouse_state, (void const*)SDL_GetMouseState };
#else
Uint32
SDL_GetMouseState(
    int* x,
    int* y)
{
    return get_mouse_state(x, y);
}
#endif

/* The game's window is the first. Looked for when there is something to do, for until then SDL may
 * not be ready, and the client is in another thread. NULL: there is none yet. */
static SDL_Window*
find_window(void)
{
    for( Uint32 id = 1; id < 16; id++ )
        if( SDL_GetWindowFromID(id) )
            return SDL_GetWindowFromID(id);
    return NULL;
}

static void
push_motion(
    Uint32 window,
    int x,
    int y)
{
    SDL_Event event = { .type = SDL_MOUSEMOTION };

    event.motion.windowID = window;
    event.motion.x = g_x = x;
    event.motion.y = g_y = y;
    SDL_PushEvent(&event);
}

static void
push_button(
    Uint32 window,
    int is_down,
    int button,
    int x,
    int y)
{
    SDL_Event event = { .type = is_down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP };

    event.button.windowID = window;
    event.button.button = (Uint8)button;
    event.button.state = is_down ? SDL_PRESSED : SDL_RELEASED;
    event.button.clicks = 1;
    event.button.x = g_x = x;
    event.button.y = g_y = y;
    SDL_PushEvent(&event);
}

static void
push_leave(Uint32 window)
{
    SDL_Event event = { .type = SDL_WINDOWEVENT };

    event.window.windowID = window;
    event.window.event = SDL_WINDOWEVENT_LEAVE;
    SDL_PushEvent(&event);
}

static void
push_key(
    Uint32 window,
    int is_down,
    int mods,
    char const* name)
{
    SDL_Event event = { .type = is_down ? SDL_KEYDOWN : SDL_KEYUP };

    SDL_SetModState((SDL_Keymod)mods);
    event.key.windowID = window;
    event.key.state = is_down ? SDL_PRESSED : SDL_RELEASED;
    event.key.keysym.sym = SDL_GetKeyFromName(name);
    event.key.keysym.scancode = SDL_GetScancodeFromKey(event.key.keysym.sym);
    event.key.keysym.mod = (Uint16)mods;
    SDL_PushEvent(&event);
}

/* Today's SDL 2 is often a library over SDL 3 ("sdl2-compat"), and that one cannot be given a text,
 * nor a wheel's whole notches: it expects them from below alone. Then they are given to the SDL 3
 * below. NULL: this is SDL 2 itself. */
static void*
find_sdl3(void)
{
#if defined(__APPLE__)
    for( uint32_t i = 0; i < _dyld_image_count(); i++ )
        if( strstr(_dyld_get_image_name(i), "libSDL3") )
            return dlopen(_dyld_get_image_name(i), RTLD_LAZY | RTLD_NOLOAD);
    return NULL;
#else
    return dlopen("libSDL3.so.0", RTLD_LAZY | RTLD_NOLOAD);
#endif
}

/* SDL 3's events of these two kinds, in the size of its SDL_Event. The numbers of the kinds are
 * those of SDL 2. */
union Sdl3Event
{
    struct
    {
        Uint32 type;
        Uint32 reserved;
        Uint64 timestamp;
        Uint32 window;
        char const* text;
    } text;
    struct
    {
        Uint32 type;
        Uint32 reserved;
        Uint64 timestamp;
        Uint32 window;
        Uint32 which;
        float x;
        float y;
        Uint32 direction;
        float mouse_x;
        float mouse_y;
        Sint32 whole_x;
        Sint32 whole_y;
    } wheel;
    Uint8 whole[128];
};

static void
push_to_sdl3(
    void* sdl3,
    union Sdl3Event* event)
{
    ((bool (*)(void*))dlsym(sdl3, "SDL_PushEvent"))(event);
}

static void
push_wheel(
    Uint32 window,
    int notches)
{
    union Sdl3Event event3 = {
        .wheel = { .type = SDL_MOUSEWHEEL,
                  .window = window,
                  .y = (float)notches,
                  .mouse_x = (float)g_x,
                  .mouse_y = (float)g_y,
                  .whole_y = notches }
    };
    SDL_Event event = { .type = SDL_MOUSEWHEEL };
    void* const sdl3 = find_sdl3();

    event.wheel.windowID = window;
    event.wheel.y = notches;
    event.wheel.preciseY = (float)notches;
    if( sdl3 )
        push_to_sdl3(sdl3, &event3);
    else
        SDL_PushEvent(&event);
}

static void
push_text(
    Uint32 window,
    int character)
{
    static char letters[256][2]; /* SDL 3 keeps the address */
    union Sdl3Event event3 = {
        .text = { .type = SDL_TEXTINPUT, .window = window }
    };
    SDL_Event event = { .type = SDL_TEXTINPUT };
    void* const sdl3 = find_sdl3();

    if( !SDL_IsTextInputActive() )
        return;
    letters[character & 255][0] = (char)character;
    event3.text.text = letters[character & 255];
    event.text.windowID = window;
    event.text.text[0] = (char)character;
    if( sdl3 )
        push_to_sdl3(sdl3, &event3);
    else
        SDL_PushEvent(&event);
}

/* What is answered: "ok", or what was asked. */
static void
run_command(
    char const* line,
    char answer[64])
{
    SDL_Window* const window = find_window();
    Uint32 const id = window ? SDL_GetWindowID(window) : 0;
    char name[64];
    int a;
    int b;
    int c;

    strcpy(answer, window ? "ok\n" : "no window\n");
    if( !window )
        return;
    if( sscanf(line, "move %d %d", &a, &b) == 2 )
        push_motion(id, a, b);
    else if( sscanf(line, "down %d %d %d", &a, &b, &c) == 3 )
        push_button(id, 1, a, b, c);
    else if( sscanf(line, "up %d %d %d", &a, &b, &c) == 3 )
        push_button(id, 0, a, b, c);
    else if( sscanf(line, "wheel %d %d %d", &a, &b, &c) == 3 )
    {
        push_motion(id, a, b);
        push_wheel(id, c);
    }
    else if( sscanf(line, "press %d %63[^\n]", &a, name) == 2 )
        push_key(id, 1, a, name);
    else if( sscanf(line, "release %d %63[^\n]", &a, name) == 2 )
        push_key(id, 0, a, name);
    else if( sscanf(line, "text %d", &a) == 1 )
        push_text(id, a);
    else if( sscanf(line, "wait %d", &a) == 1 )
        usleep((useconds_t)a * 1000);
    else if( strncmp(line, "leave", 5) == 0 )
        push_leave(id);
    else if( strncmp(line, "size", 4) == 0 )
    {
        SDL_GetWindowSize(window, &a, &b);
        snprintf(answer, 64, "%d %d\n", a, b);
    }
    else
        strcpy(answer, "what?\n");
}

static int
open_port(void)
{
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t size = sizeof(at);
    int const listener = socket(AF_INET, SOCK_STREAM, 0);
    FILE* told;

    if( listener < 0 || bind(listener, (struct sockaddr*)&at, sizeof(at)) != 0 ||
        listen(listener, 1) != 0 || getsockname(listener, (struct sockaddr*)&at, &size) != 0 )
        abort();
    told = fopen(getenv("WINDOW_HAND_PORT_FILE"), "w");
    if( !told )
        abort();
    fprintf(told, "%d\n", ntohs(at.sin_port));
    fclose(told);
    return listener;
}

static void*
serve_connections(void* unused)
{
    int const listener = open_port();

    (void)unused;
    for( ;; )
    {
        char line[128];
        char answer[64];
        int const peer = accept(listener, NULL, NULL);
        FILE* const from = peer < 0 ? NULL : fdopen(peer, "r");

        if( !from )
            continue;
        while( fgets(line, sizeof(line), from) )
        {
            run_command(line, answer);
            if( write(peer, answer, strlen(answer)) < 0 )
                break;
        }
        fclose(from);
    }
}

__attribute__((constructor)) static void
start_serving(void)
{
    pthread_t thread;

    if( getenv("WINDOW_HAND_PORT_FILE") )
        pthread_create(&thread, NULL, serve_connections, NULL);
}
