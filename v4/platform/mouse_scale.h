#ifndef V4_PLATFORM_MOUSE_SCALE_H
#define V4_PLATFORM_MOUSE_SCALE_H

/*
 * The mouse in a window that the processor draws into, on a display with several pixels for a
 * point. v3 takes SDL's events for points of the window (platform_pointer_map.h), as SDL 2 says.
 * But where SDL 3 is under it (sdl2-compat, which Homebrew installs as SDL 2) they are counted in
 * the pixels of the SDL_Renderer that such a window has, and a click is twice as far from the
 * corner as the mouse. By the renderer's scale it counts points again; SDL 2 itself does not look
 * at that for events. Nothing is drawn meanwhile.
 *
 *     MouseScale_Begin(window);
 *     PlatformWindow_PollCommands(window, bus);
 *     MouseScale_End(window);
 */
struct PlatformWindow;

/* Before the events are read: SDL gives mouse positions in points. */
void
MouseScale_Begin(struct PlatformWindow* window);

/* After the events are read. */
void
MouseScale_End(struct PlatformWindow* window);

#endif
