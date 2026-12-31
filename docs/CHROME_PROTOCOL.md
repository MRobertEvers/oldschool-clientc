# The chrome protocol

How the plugin chrome (rail, sheet, handle, pinned cards, pop-out windows)
reaches the screen on every platform. Agreed with the owner on 2026-12-28.
The look it draws is the canvas "ToriRS chrome redesign"
(https://claude.ai/artifact/4sYBoyEJkGrWYEkDj8dG4A).

Status: **the default since 2026-12-28** on macOS, Windows, Android and the web,
except in low memory mode (`TORIRS_LOW_MEMORY=1`), which keeps the presentation
it had, in the map editor, and in an Android app too old to have the Java half.
`TORIRS_CHROME_EXECUTOR=native|web|browser` names one. "Build order" at the end
says what exists.

## The idea

`torirs_chrome` is one C library that owns everything with a state: widgets,
layout, scrolling, focus, hit testing, text editing, which page is open. It
sends **commands**; each platform has one **executor** that carries them out.

An executor may create any native object it likes: a View, an Activity, an
NSWindow, an HWND, a canvas. It may **not** create a native button, checkbox or
list. It is told which surfaces should exist and what is painted on them, and
it reports what the person did.

```
C -> executor                               executor -> C
  SURFACES  every surface that should exist   FACTS    what this platform is, now
  PICTURE   one surface, painted whole        SURFACE  opened, resized, closed, refused
  IMAGE     pixels a picture refers to        INPUT    pointer, wheel, key, text
  EDIT      a text field is active, or none   ANSWER   to one ASK
  ASK       one question                      RESTART  I lost everything, say it again
```

## Why not commands that describe widgets

That is what `ToriRSChromeCmd` does today (`src/ui/torirs_chrome_exec.h`), and
it is why the native executors were given up for a WebView. Each executor had
to rebuild the widget tree from a stream of changes and keep its copy equal to
the model's. The bugs on record are all that copy drifting: the front tab was
never sent; a recycled widget handle was taken for the old widget; rows were
added in handle order, so Save stood above its settings; a page's reset and its
contents travelled on two channels and could arrive in either order.

Here an executor keeps no copy of anything that can drift. A picture replaces
the last one. The surface list replaces the last one.

## Rules

1. **Whole, never a change.** `SURFACES` always lists every wanted surface;
   `PICTURE` always carries the whole picture. A lost, late or repeated message
   is repaired by the next one.
2. **Ids are never reused** in a session. Anything that names an id nobody
   wants any more is dropped, by both sides, without comment.
3. **Nobody waits.** No call returns an answer. `ASK` has an id and its
   `ANSWER` comes later. Layout never depends on one.
4. **Every ask ends.** With a result, with "cannot", or with "cancelled" when
   the executor restarts or the link closes.
5. **One unit: device pixels.** `FACTS` says how many make a dp. An executor
   never scales, so nothing is rounded twice.
6. **Nothing is sent when nothing moved.** A steady frame compares two
   integers and returns.
7. **C measures text.** `TEXT` carries the x of every glyph. Platforms measure
   text differently, and a difference would be a layout bug on one of them.

## Surfaces

C asks by purpose; the executor chooses the object.

| Role | Purpose | macOS | Android | Windows | Web |
|---|---|---|---|---|---|
| `RAIL` | the icon column | child window | View | child HWND | canvas |
| `PAGE` | the open plugin page: dock or sheet | child window | View | child HWND | canvas |
| `HANDLE` | the draggable tab on a phone | - | View | - | canvas |
| `CARD` | a pinned card over the game | child window | View | child HWND | canvas |
| `WINDOW` | a popped-out page | NSWindow | refused | top-level HWND | refused |
| `SCREEN` | a page that takes the whole screen | refused | Activity | refused | refused |

A wanted surface is `{ id, role, x, y, w, h, z, title }`. The box is in the client's
window, except for `WINDOW`, where x and y are a hint and w and h the size it
opens at. The life of one:

```
wanted -> OPENED (w, h) -> RESIZED (w, h)* -> CLOSED by the person, or dropped by C
       \-> REFUSED: C falls back (WINDOW -> PAGE, SCREEN -> PAGE)
```

C paints a surface only after `OPENED`, at the size it was told, which may not
be the size it asked for. After `CLOSED` or `REFUSED` the id is dead: C drops
it from the next list, and asks again only with a new id.

**An Activity pauses the game's Activity**, and one that covers it entirely can
cost the game its drawing surface. So `SCREEN` is for a page nobody plays
behind. Everything used during play is a View in the game's own Activity.

## Pictures

A picture is an array of 32-bit words, the same bytes on every platform, so it
can go through JNI, `postMessage` or a file without conversion. Each command is
one header word, `op | words_after << 8`, then its words. An executor skips an
op it does not know, by the length.

| Op | Words |
|---|---|
| `CLIP` | x, y, w, h. Replaces the clip; it does not nest. |
| `FILL` | x, y, w, h, radius, argb |
| `STROKE` | x, y, w, h, radius, width, argb. Drawn inside the box. |
| `LINE` | x0, y0, x1, y1, width, argb |
| `TEXT` | face, size, x, baseline, argb, then per glyph: `byte | x_offset << 8` |
| `IMAGE` | x, y, w, h, image id, alpha |

`size` is the em in 1/64 pixel. `x_offset` is from `x`, in pixels. The faces
are the client's own font files; an executor loads the same bytes C measured.

Before the first `CLIP` the clip is the whole surface. A picture starts with a
`FILL` of the surface, or the surface shows through (a card's corners).

Five of these are the display list the chrome already makes
(`struct ToriRSChromePrim`). New are the corner radius and that text is copied.

## Facts

Sent once at the start and again, whole, whenever one changes:

- `window_w`, `window_h`; `dp_milli`, device pixels per 1000 dp
- `safe_left/top/right/bottom`; `cutout`: none, left, right, top, unknown
- `keyboard_h`, how much the soft keyboard covers
- `pointer`: touch or mouse; `dark`: the system's dark mode
- `roles`: a bit per role this executor can open

C keeps the last copy and reads it freely. Before the first one it opens
nothing.

The rail goes in the margin without the cutout, when it fits there (an iPhone
keeps one on both sides), and stays: no handle, no sheet to open. When `cutout`
is unknown it stays a handle, so no icon can end up under a notch.

## Input

`{ surface, kind, x, y, window_x, window_y, button, amount, text, time_ms }`: the
point in that surface's pixels, and in the window's, because a dragged handle
moves under the finger. A press, its moves and its release all come from the surface where the
press began, wherever the finger goes. A `CANCEL` ends a press that will not be
released (the system took the gesture).

C turns these into scrolling, flicks, drags of the handle and presses. An
executor decides nothing: it does not tell a tap from a drag.

On a desk the game's window keeps the keyboard. Its keys, and the clipboard
chords, go to the page's active field until the person clicks the game; a
popped-out window hands on what is typed at it. A phone's keyboard comes the
same way: an active field asks for it as the chat line does, `keyboard_h` says
what it covers, the page ends above it and scrolls the field into view.

`EDIT` says that a text field is active: its surface, box, contents and
selection. Where typing needs a real field (a phone's keyboard, an IME) the
executor puts one there and sends back `TEXT` with the whole new contents.
Elsewhere it ignores `EDIT` and sends keys.

## Items: the client's own buttons and views

A system that is not a plugin puts a button, a toggle or a view on the rail
through `ui/torirs_chrome_items.h`, and is called when the person uses it. They
stand at the foot of the rail, or at the end of its list when it is too short
for everything. No executor knows of them: they are cells of the rail's picture.

```c
struct ToriRSChromeItems* items = App_ChromeItems(app); /* NULL: no such rail */
struct ToriRSChromeItemDef const def = {
    .kind = TORIRS_CHROME_ITEM_TOGGLE,   /* or _BUTTON */
    .title = "Fullscreen",
    .icon = TORIRS_CHROME_ICON_MAXIMISE,
    .user = me,
    .pressed = my_pressed,               /* (user, item) */
};
int item = ToriRSChromeItems_Add(items, &def);
ToriRSChromeItems_SetOn(items, item, 1); /* the owner says it; a press does not */
```

A `_VIEW` has a page in the plugin window instead of `pressed`:

- `build(user, page)` declares it with the toolkit's own widgets, and gives a
  number to each it wants to hear of:
  `ToriRSChromeItemPage_Control(page, MY_SAVE, ToriRSChrome_Button(page->ui, page->panel, "Save"))`.
- `event(user, event)` has that number, and the widget to ask what it holds.
- `shown(user, item, 1 or 0)`, optional: the page came up or went away.
- `ToriRSChromeItems_Changed(items, item)` has it built again; the scroll and the
  field being typed in are kept.

`SetHidden`, `SetAttention` and `Remove` do what they say. With plugins off, in
low memory mode and in the older presentations `App_ChromeItems` is NULL, and the
system keeps whatever way in it had. A still frame reads one more integer.

The first users are the web page's own controls (`platform_web_items.c`): full
canvas, fullscreen and, in a `MEMTRACE=1` build, the heap profile, which is a view.
The rail's title is what the pointer is on, and the web shows it as a tooltip.

## Asks

`CLIPBOARD_READ`, `FILE_PICK`, `FILE_SAVE`, `OPEN_URL`. Only things that cannot
be known in advance. What can be known is a fact.

## Threads

The link is used from the client's own thread only. An executor whose toolkit
lives on another thread (Android's UI thread) copies on both ways in and out;
nothing here starts a thread or takes a lock that the toolkit holds.

## The handle's place

`ToriRSChromeHandle_Place` is a pure function: window, blocked boxes, and the
place the person chose go in; the place now comes out. While the chosen place
is covered it answers the nearest free one, and the chosen place again when it
is clear. It never answers a place over a blocked box; with none free it says
so and the handle is not wanted. Every platform uses it.

## What it may cost

The owner's rule (2026-12-28): extremely cheap, and free when plugins are off.

- **User plugins off** (`[ui:boot] plugins=0`, `TORIRS_PLUGINS=0` or `none`): no
  plugin window, no compositor, no executor, no surface, no font, no rail. The
  frame tests one NULL pointer.
- **On, nothing open, nothing moving:** the executor is asked for reports, and a
  handful of integers are compared. Nothing is allocated, sent, painted or
  measured. No JNI call, no Objective-C object made.
- **Something moved:** the picture is built once into words that are kept, and
  sent only if it differs from the one on the screen.
- **Memory** is made when it is first needed: the link and the adapter when the
  rail is shown, a surface's pixels when it is open, a font when it is first
  drawn in. Pixels the platform has are not kept twice; after a `RESTART` the
  rail is asked to say its icons again.

Numbers are under "Measured".

### Measured

macOS, 2026-12-28, -O2/-O3, a 1200x800 window at 2x, plugins on:

| | |
|---|---|
| A still frame, rail and page up | 1342 instructions, 90 ns, no allocation in 100,000 frames |
| The whole client's frame, for scale | 3.8 to 4.0 million instructions |
| A page repainted, 600 primitives | 424,000 instructions, only when it changed |
| Bound but never shown | nothing beyond one 16 KB page |
| The rail's pixels | 1.1 MB |
| An open page's pixels (600x1600, two buffers) | 7.5 MB, given back when it closes |

Android, the emulator (API 31, 2220x1080), PSS of the whole client: 160 MB with
plugins off, 168 MB with plugins on and the handle up, 176 MB with a page open.
No thread is added. The WebView this lane once had cost 34 to 60 MB and 28
threads (Moto X, 2026-09-02).

Windows 11, 2026-12-28, the 64-bit client with the software renderer, a
1200x800 window at 1x, Client Settings open, every process it started counted:

| | Private memory | Processes | Threads |
|---|---|---|---|
| Plugins off | 157.4 MB | 1 | 5 |
| The old chrome (WebView2) | 384.7 MB | 7 | 193 |
| This one | 174.0 MB | 1 | 5 |

The question a still frame asks takes 11 to 33 ns. The 32-bit client, the one
for XP, draws the same pages pixel for pixel.

A surface keeps its picture's words and no pixels: 200 pop-outs leave the same
16 GDI and 4 USER objects.

Chrome on macOS, 2026-12-28, a 1400x850 page, the plugin list open: the new
chrome adds no document and three elements to the page (the old one an iframe,
300 elements and 1 MB of script heap); the frame's time is the same with either.
A still frame makes no call out of the module: what happens on the page is
written into the client's memory when it happens. With plugins off neither
loads; the old bundle used to load at every start.

## Keeping executors honest

- `ui/test/torirs_chrome_link_test.c` drives the C side with an executor that
  opens late, refuses, closes in the middle of a press, resizes, repeats old
  messages and restarts.
- `ui/test/torirs_chrome_items_test.c` (`make test-chrome-items`) presses the
  client's own items on a painted rail, long and short.
- `ui/test/torirs_chrome_raster_test.c` draws one page at nine scales with the
  portable painter and, on macOS, with Core Graphics, and compares them. It
  found icons standing left of their middle on macOS and Android.
- `platform/test/win32_chrome_test.c` uses the Windows executor with window
  messages: a drag off the surface, a press taken away, a fine wheel, a resize
  heard late, 200 pop-outs.

- `tools/web/web_chrome_check.mjs` (`make test-web-chrome`) uses the page in a
  desktop Chrome, an iPhone-shaped WebKit and an Android-shaped Chrome: opens a
  plugin's settings, types, scrolls, drags the handle, turns the phone round.

## What it replaces

`ToriRSChromeCmd` and its shadow, `ToriRSChromeRailSnapshot` and its intents,
the `surface_*` callbacks, `TORIRS_CMD_PLATFORM_CORNER_YIELD`,
`PlatformWindow_PluginChromeShow`, the `PluginBrowser` family and the HTML
bundle. Each stays until its replacement has been used on its platform.

## Build order

1. The protocol, the link, the handle's place, tests. **Written.**
2. macOS executor. **Written.**
3. Android executor: handle and sheet. **Written**; used on the emulator and a Moto X. Typing into a field goes the
   way the web's does and has not been tried there. `ASK` is not carried yet.
4. The new theme: flat, round corners, switches **(begun:
   `torirs_chrome_theme_graphite`)**; still to come are touch sizes, flick
   scrolling and the plugins that draw their own boxes.
5. Windows executor, one for XP and everything after it. **Written**; used on Windows 11 in both builds, not yet on an XP machine. The
   pictures are painted by `ui/torirs_chrome_raster.c`, which Linux can use.
6. Web, with the iPhone's margins: `platform_web_chrome.{c,js}`. **Written**;
   not yet used on a phone in the hand. Then Linux.
7. Delete the HTML bundle and `ToriRSChromeCmd`.
8. Pinned cards, new widgets, search.
