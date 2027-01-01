# The v4 client

A client for Old School RuneScape and for four revisions of 2004 (225, 245.2, 254, 289), in C. It runs on a Mac, on Linux,
on Windows, on Android and in a browser.

It is built beside v3 (`src/`, `3rd/`): it links v3's libraries unchanged (the world, the component tree, the script
machine, the network, the cache, the renderers) and has code of its own in place of `src/app` and `src/main`. What is in
`v4/` is that code. A file of v3's is not changed for it.

Where to begin:

| To know | Read |
|---|---|
| what the client does in a frame | `game/game_core.h`, then `game/step.c` |
| what GameCore has | `game/core.h` |
| what a packet does | the switches in `game/packets_data.c`, `game/packets_interface.c`, `game/packets_world.c`, then `game/changes.c` |
| what a module is for | the comment at the top of its header. `settings/settings.h` and `maploading/map_loading.h` are good first ones |
| how a file or an upload is asked for | `scheduler/io_queue.h` |
| what may call what | `tools/layers.py`, `tools/boundaries.py` |

## The main loop

It is this, once a frame, on every platform (`platform/main.c`, `platform/frame_loop.c`, `game/game_core.h`):

    while( GameCore_Step(core, io, ...) )
        PlatformX_PumpIO(px, io);
    PlatformX_PresentPicture(px, GameCore_GetPicture(core));
    GameCore_EndFrame(core, ...);
    /* Tasks until the next frame, in the same shape: while( GameCore_RunUntilDeadline(core, io, ...) ) PumpIO */
    PlatformX_WaitUntil(px, next_frame);

`io` is the queue of requests (`scheduler/io_queue.h`) and nothing else. The game writes into it what it wants, and
returns. The platform does what it can, and returns. The game reads what is done, and continues where it was.

- `GameCore_Step` returns true: there is something new in the queue that is wanted for this picture. Pump, and call it
  again in the same frame.
- It returns false: the picture is made, with what has come by then. Draw it.

The game never calls the platform for a file, a socket or the GPU, and never waits for one.

### What crosses between the game and the platform

All of it is data, but for two functions that the platform hands in: the clock, and the makers of vertices (rule 1).

| From | What | Where |
|---|---|---|
| platform | keys, pointer, bytes of the server, the size of the window, what was done in the plugins' window | records on the command bus, `GameCore_CommandBus` |
| platform | what it has and can: renderer, thread, sound, touch | `struct PlatformFeatures`, `GameCore_SetFeatures` |
| platform | what it has measured: memory, and the Status page's numbers while that is open | `GameCore_SetMemoryUsed`, `GameCore_SetClientStatus` |
| platform | random words for the seeds of logins, once at the start | `game/game_config.h` |
| game | reads, writes, downloads, uploads to the GPU | the queue, `scheduler/io_queue.h` |
| game | the picture | `GameCore_GetPicture` |
| game | a zone is shown or released, somebody has moved, a sound plays | two buffers of commands, `scene/commands.h` |
| game | what the plugins' window shows | `GameCore_GetPluginWindowContent` |
| game | a page to open, the on-screen keyboard, where the login form is, the session to keep | `GameCore_TakePageToOpen`, `GameCore_TakeKeyboardRequest`, `GameCore_TakeLoginForm`, `GameCore_TakeSessionToKeep` |

### How things travel

**A packet.** Its bytes come over the command bus. Session makes packets of them, and keeps those until the server's tick
is whole. In a step GameCore posts each packet on the main strand (`game/step.c`), and there it runs at once, to its end
(`game/packet.c`). It calls the one function of GameCore for what changes, such as `GameCore_SetStat`: that writes the
module and tells everyone whom it concerns.

**A click.** Device has the button, Pointer finds what is under it, and `game/click.c` makes of that scripts to run and
packets to send.

**A model that is not loaded.** Whoever shows it locks an id in Scene and goes on. Scene has a request ready. GameCore
starts a Task for it (`game/scene_loads.c`), which puts a read into the queue and sleeps; the platform reads; the Task
decodes, makes the vertices that the renderer wants, and puts the upload into the same queue. Then the id is ready, and
the next picture shows it.

**A new map.** MapLoading says what is next, one Task does it (`game/map_loading_task.c`). The background thread makes
the map from a parcel of bytes, the main strand puts it in.

## The layers

    platform/      the machine: window, files, sockets, sound device, renderers
    game/          GameCore: owns every module, and says who does what, and when
    duelisteners pluginsnapshots pointer
    interface gameframe chat title settingspickers painter sailing overlays minimap worldmap maploading
      worldbuilder actors recipes sound plugins pluginobjects pluginwindow
    world playerdata settings scene scripts conditions modelbuilder plugindrawing
    scheduler configs session mapmaking
    timing camera device canvas picture phone text revision worker compare
    v3's libraries

A module may call those in a lower layer, never one beside or above it. GameCore is over all modules and is the only one
that coordinates them. `tools/layers.py` has the list, and `make -C v4 check` and `make -C v4 dependencies` refuse what
breaks it. The platform sees a few headers of v4 only, those where it is the other side: GameCore's, the queues, the
picture, the kinds of background work. They are listed there too. What a module may use of v3 is written in `tools/boundaries.py`.

### Between the platform and the modules

| Folder | What it does | What it does not |
|---|---|---|
| `platform/` | The main loop, the window and its input, files, sockets, sound devices, renderers, the one background thread. `web/`, `android/` and `win32/` have what those do in another way, `es3/` what the first two share | Does not know the rules of the game |
| `game/` | GameCore. The order of a frame, one function for each packet and each kind of change, the Tasks, and the answers to what modules, scripts and plugins ask for. It decides who controls the camera and whom it follows | Calls no function of the platform that does IO or can wait |

### Modules that ask several of the layer below

| Folder | What it does | What it does not |
|---|---|---|
| `duelisteners/` | Finds which client scripts are due and in which order: timers, those that listen for a change, those that the client queues | Runs none |
| `pluginsnapshots/` | Reads the world, the interface, the player's data and the cache's types for plugins, in the words of their contract | Changes nothing |
| `pointer/` | Finds what is under the pointer; clicks, drags, the item that is held, the open menu and its rows | Sends nothing to the server |

### What the player sees, hears and touches

| Folder | What it does | What it does not |
|---|---|---|
| `interface/` | Has the components: what is open and where, their values, the layout, the list that is drawn | Loads nothing and runs no script |
| `gameframe/` | Builds the frame round the game for a client of 2004, from RevConfig | Does nothing with it afterwards: `interface/` does |
| `chat/` | The lines that were said; the chat box of 2004 with the line that is typed, the report screen, the word filter | Sends nothing |
| `title/` | The screens before the game: menu, login form, saved accounts, the message of a refused login | Does not log in |
| `settingspickers/` | The two windows in which a colour or a number is chosen in "All settings" | Does not set the varp |
| `painter/` | Finds what of the world is seen, and in which order it is drawn | Writes nothing into the world, and draws nothing |
| `sailing/` | Calculates how the waves lift a boat and where its deck is drawn; the helm | Does not move boats: `world/` does |
| `overlays/` | Lists what is drawn over the world: health bars, damage, names, speech, the hint arrow | Does not look for actors: each is handed to it |
| `minimap/` | The map in the corner: its image, icons, dots, flag | Looks up no loc, npc or player |
| `worldmap/` | The large map: its squares, icons, zoom, dragging, heat map | Reads no file |
| `maploading/` | Decides which zone of a new map is built next and which old ones are used again; keeps the packets that wait for the map | Builds, loads and draws nothing |
| `worldbuilder/` | Reads a finished region or zone from its bytes, a piece at a time | Changes nothing that is in use |
| `actors/` | Applies PLAYER_INFO and NPC_INFO to the world | Knows neither the cache nor the varps: it asks |
| `recipes/` | Writes down how a player, npc, loc or item looks, as a list of steps | Builds no model |
| `sound/` | Decides what plays and how loud: effects, sounds of places, the song | Has no samples |
| `plugins/` | Holds v3's plugin host and what is kept for it | Does not decide what a plugin may do |
| `pluginobjects/` | Keeps the objects and models that plugins put into the world | Draws nothing |
| `pluginwindow/` | Makes the content of the plugins' window beside the game, as data | Knows no window |

### The game's state, its assets, its scripts

| Folder | What it does | What it does not |
|---|---|---|
| `world/` | Owns the map and every player, npc, loc, item, projectile, graphic and boat, and says which model each shows | Has ids of models and no models; knows no types of the cache |
| `playerdata/` | Owns what the server and the scripts have said of the player: varps, varbits and varcs, skills, inventories, friends and ignored, the chat's filters, what a menu may offer, 2004's settings, loot. Notes each varp that is written, also by a script | Informs nobody: GameCore takes the notes |
| `settings/` | Owns what the player has set of this client: volumes, size and filters of the picture, window mode, frame rate, renderer; what each may be; when they are saved. They lie in v3's struct for its script operations, and only this module touches them there | Reads and writes no file, and informs nobody: GameCore takes what has changed |
| `scene/` | Owns every asset, under an id that is there before the asset is; writes commands for the renderer and the mixer | Loads nothing, and does not know who draws |
| `scripts/` | Runs one client script (CS2), from its start to its end | Does not choose which one, or when |
| `conditions/` | Works out the conditions of 2004's interfaces (CS1) | Does not look for changes: it is told of them |
| `modelbuilder/` | Builds one model or one item icon from several, by a list of steps | Loads nothing: it lists the models that it needs |
| `plugindrawing/` | Collects the shapes and texts that plugins draw, and finds where something of the world is on the canvas | Does not draw them |

### Turns, types, the server

| Folder | What it does | What it does not |
|---|---|---|
| `scheduler/` | Runs the Tasks and the strands within a given time, and has the queue of requests | Does not call the platform, and does not know what a Task does |
| `configs/` | Answers what the cache says of a type: npcs, items, locs, sequences | Opens no cache: it is handed what it answers from |
| `session/` | Has the connection to the server, its ciphers and whole server ticks | Does not know what a packet means |
| `mapmaking/` | Builds a region or a zone from a parcel of bytes, on the background thread or here | Sees nothing of the running game |

### Foundations

| Folder | What it does | What it does not |
|---|---|---|
| `timing/` | How long a frame is, how many steps are due, how long Tasks may run | Reads no clock: it is told the time |
| `camera/` | The arithmetic of the camera: where the eye is and where it looks, a step at a time | Does not know the world, or who controls it |
| `device/` | Keys, buttons and pointer, and what of them changed in this frame | Does not say what they mean |
| `canvas/` | Calculates the size of the canvas and its place in the window | Keeps nothing |
| `picture/` | Moves what stands on a boat's deck to where that deck is drawn: a calculation, for who draws and for who looks what is under the pointer | Does not know the boats: it is given where each deck is |
| `phone/` | What differs on a phone: the client's type, the canvas, the on-screen keyboard, the mark of a tap | Calls no phone |
| `text/` | The two sorts of markup that a text may have, and how a text of 2004 is escaped, for `<` was a letter then | Draws no text, and knows no font |
| `revision/` | Has what the manifest and RevConfig say this client is | Is not changed after it was loaded |
| `worker/` | The numbers of the kinds of background work and what each is given; the makers of vertices | Starts no thread, and does none of the work |
| `compare/` | Test equipment: a number for each part of the game's state | Has no part in a game that somebody plays |

`test/` has the tests, `tools/` the checks and the comparisons with v3.

## The platforms

Each has one renderer for the GPU, the software renderer, and one that draws nothing, for tests. One that does not start is
replaced by the software renderer.

| | Renderer for the GPU | Sound | Window for the plugins |
|---|---|---|---|
| Mac | `gl3`: OpenGL 3 | SDL | beside the game |
| Linux | `gl3` | SDL | none |
| Windows: 32-bit for XP and later, 64-bit for 10 and 11 | `d3d9`: Direct3D 9. The 32-bit client starts with the software renderer | none | beside the game |
| Android 5 and later | `gles3`: OpenGL ES 3 | v3's device | in the app |
| Browser with WebAssembly SIMD | `gles3`: WebGL 2 | v3's device | in the page |

What differs between machines, compilers and browsers, and why the code is as it is there, is in
`docs/platform_quirks.md`. What a platform does in another way stands in a folder of its own, `web/`, `android/`, `win32/`;
Linux is the Mac's code.

The bar at the window's top has the look of the plugins' rail (`platform/title_bar.h`): it is drawn by the client on Windows
10 and later and on Linux, and a Mac's own is given the colour.

## What is not here

- The map editor, the driver for quest tests, the script debugger, the panels for developers and HD models: they are v3's.
- On Linux the window of the plugins, and on Windows sound.
- WebGL 1, and v3's client in plain JavaScript for a browser without WebAssembly.
- In a browser, Old School's caches before revision 237: the keys of their maps are not sent to a page.
- The brightness row in the options of the 2004 versions. Old School's slider works.
- v3's translation of often used scripts into machine code.

What is v3's still: some 600 of its files are linked, most of them because of `game/`, which hands v3's structs to v3's
functions. The largest of these structs is the host of the scripts (`core->cs2`): what each script listens for, the marks
of what has changed, the clans and the exchange lie in it side by side, and many files of `game/` name it.

`make dependencies` says how many of v3's files each module needs to be linked by itself. The heaviest are `mapmaking/`
(65: v3's builder of a map), `pluginwindow/` (38: its panel, and the controls that are drawn in it), `pointer/` (36: its
walk over the components), `revision/` (32: its readers of RevConfig) and `configs/` (31: its tables of types).

## Build and run

On a Mac, with SDL2 from Homebrew (`brew install sdl2`), or on Linux with gcc (`libsdl2-dev libgl-dev zlib1g-dev`). `B`
names an object directory; take one of your own.

    make -C v4 -j8 B=mine              v4/build/mine/torirs4
    v4/build/mine/torirs4 --manifest manifests/manifest_osrs243.ini
    v4/build/mine/torirs4              without arguments it lists its options

Or, built and with a server of its own: `./launch run osrs243 --v4`, `./launch run osrs243-web --v4` for the page, and
`--v4 --client android` for a phone (`profiles/README.md`, "The v4 client").

The manifest says which cache (`dir`), which revision and which server (`host`, `port`: this computer, in this one and in
most others). No cache is in the repository. `--renderer` chooses one of the platform's renderers, `--mobile WxH@D` runs the
client as on a phone, and `--replay FILE` plays a recording in place of a server. Asserts are on; `RELEASE=1` turns them
off. `TELEMETRY=0` compiles out all that only measures; give either a `B` of its own.

On Linux a release can be built for what it does most, from recordings that are played in it:

    make -C v4 -j8 B=fast RELEASE=1 PROFILE=make      a client that counts, into v4/build/fast.profile
    v4/build/fast/torirs4 --manifest ... --replay FILE --turn-camera --seconds 60      several, with each renderer
    make -C v4 B=fast clean && make -C v4 -j8 B=fast RELEASE=1 PROFILE=use

    make -C v4 commands                compile_commands.json, for an editor
    make -C v4 B=mine clean

**In a browser** (needs Emscripten):

    make -C v4/platform/web -j3                 the page, in v4/build/web/page
    make -C v4/platform/web -j3 DEBUG=1         with asserts and names, in v4/build/web_debug
    make -C v4/platform/web -j3 PROFILE=none    without what runs have counted (platform/web/profile/README.md)
    make -C v4/platform/web test                the tests of its JavaScript (Node)
    python3 v4/platform/web/serve.py --port 8470     serves the page, on 127.0.0.1 alone
    python3 v4/platform/web/make_folder.py FOLDER    the page as a folder for any web server

That folder can stand under any address, beside another client's page: it keeps its files in a browser database of its
own. The game's server is then `/ws` of the same host, and a world with accounts asks the host that the page came from.

Before the client starts the page measures the device and asks for the renderer, the frame rate and low memory mode, once
a tab (`platform/web/device_check.js`; `?devicecheck=0` does not ask, `=1` always does). What a player answered on v3's page
holds here. A machine that is too slow for the game is offered flat colours: `TORIRS_COMPAT=1`, on a desktop too, draws every
face in one colour by the software renderer, and has no plugins.
Below a score of 5 our own server keeps the window fixed at 765 x 503 (`game/device_lock.h`).

A page that is loaded again goes on with its session: the client gives it a key after each login (`GameCore_TakeSessionToKeep`),
the tab keeps that (`platform/web/kept_session.js`), and the next page starts the client with it, `--user NAME --resume KEY`,
which every platform takes. Only Old School's servers know such a key; in 2004 the login form comes.

**For Windows**, made on a Mac or on Linux (needs MinGW: `brew install mingw-w64`):

    make -C v4/platform/win32 -j3 check-image              32-bit, Windows XP and later: v4/build/win32/torirs4.exe
    make -C v4/platform/win32 -j3 LANE=win64 check-image   64-bit, Windows 10 and later: v4/build/win64/torirs4.exe

`check-image` says what of the file Windows would refuse. `DEBUG=1` is the one with asserts.
Beside the client it makes `machine_test.exe`, which tries on a Windows machine what can only be tried there. `MEMPROF=1`
lists at the end who holds the memory.

    v4/platform/win32/make_trial.sh FOLDER             a folder to be copied onto a Windows machine, with a page of steps

**For Android** (needs the SDK and the NDK; `NDK=` names another one):

    make -C v4/platform/android -j8                      v4/build/android/ToriRS-v4.apk, both ABIs
    make -C v4/platform/android -j8 ABIS=armeabi-v7a     one of them
    v4/platform/android/phone.sh install                 onto a phone that adb sees

## Test

    make -C v4 -j8 B=mine test-x       one test: v4/test/x_test.c
    make -C v4 -j8 B=mine MODS="timing" test-frame_tier     compiles only those directories
    make -C v4 check                   the rules below that a machine can check, and the lists of this file. Seconds, no build
    make -C v4 B=mine dependencies     what each module needs to be linked by itself; none may need more than before
    make -C v4 B=mine uncalled         functions of v3 that v3's app called and nobody calls now, if they are new
    make -C v4 -j8 B=mine test         all of the above and every test

A test `x_alone_test.c` links the module `x` with what it needs and nothing else. Many tests of the whole game need a
cache beside the repository. `v4/tools/test_asan.sh "scheduler configs" scheduler_alone` runs tests under ASan and UBSan.

While you work, run the one test that is about your change, and `check`. Tests run hidden and silent with
`TORIRS_WINDOW_HIDDEN=1 SDL_AUDIODRIVER=dummy`.

    python3 v4/tools/play_through.py FOLDER --client v4/build/mine/torirs4

plays the client against a server of its own, with the mouse and the keys, through quests, shops, fights, skills, settings
and cities, and says pass or fail for each thing it tries. A picture of each is in the folder: look at them.
`--only bank fight` plays those steps alone. It needs v3's server, built (`src/build_opt/torirsserver`, or `--server`),
and its content. It drives the client through `--agent-port N`, as you can with `v4/tools/play_hand.py`. That port puts
clicks and keys on the command bus, behind the window. With `--window-input` they go in through the client's hidden
window, as SDL's own events (`v4/tools/window_hand.c`), so what the window does with a mouse is tested too: use it
after a change to the window, the mouse or the scaling.

## Compare with v3

v3 is the pattern for how the client behaves. Both are given the same input, and what they do is compared.

    v4/tools/build_v3_reference.sh                          builds the v3 to compare with, in build/v3_reference
    v4/tools/compare.py v3 "v4/build/mine/torirs4 --replay {recording} ..."
                                                            the state after every server tick of one recording
    v4/tools/compare_all.sh v4/build/mine/torirs4           every recording of v4/compare/recordings.txt
    v4/tools/compare_all.sh --v3-ways                       the same, with a v4 that also repeats v3's known faults
    python3 v4/tools/compare_clicks.py v4/build/mine/torirs4 all     the same clicks must send the same packets

The recordings are not in the repository. They hold names of players: neither they nor anything out of them may be
committed.

## Memory

A revision's profile says it, `[memory]` in its RevConfig (`revconfig/README.md` has every key). What v4 does
with a key where v3 does something else, or less:

- `world_ahead_mb=0`: the zones of the map in use are freed before those of the next one are made, one at a time
  (`GameCore_HasRoomForTwoMaps`). Any other value: both maps.
- `cache_npc_bodies_kb`: four times as much is what Scene keeps of all assets that nothing shows now, npcs'
  bodies among them: models, icons, sprites, animations, sounds (`RevisionRules_CacheLimits`).

Low memory mode is the revision's `[..@lowmemory]` sections: `[memory@lowmemory]` (one map at a time, less kept) and
`[detail@lowmemory]` (what the original client of the revision left out in its own). It is on by the player's switch
(`TORIRS_LOW_MEMORY=1`), by `--low-memory`, or by a manifest with `[client:args] arg=--low-memory`. No key says that it
draws with the processor: that is decided before RevConfig is read (`platform/renderer_run.c`).

Measured on 2026-12-31. The client says both at its end: what the process holds, and what of it ToriMem has given out.

| What | Where | The process | ToriMem |
|---|---|---|---|
| Revision 243, a recording with many interfaces, 45 s at 1280 x 720, the camera turning, asserts on | Mac, `gl3` | 450 MB | 119 MB |
| the same | Mac, `soft` | 281 MB | 119 MB |
| the same | Mac, low memory mode | 282 MB | 116 MB |
| Revision 289, 100 players in Varrock, the highest of three runs | Windows 11, the 32-bit client | 54.8 MB | |

So for Old School low memory mode saves what the GPU would take, and little else.

## Speed beside v3

Milliseconds, v3 -> v4. One recording with five teleports in 70 s, the camera turning, 1066 x 523, no plugins, on a small
Linux computer with its own GPU; the clients in turn, four or five runs each, both built with what other recordings had
counted (2026-12-31).

| | OpenGL | Software | Browser, WebGL 2 | Browser, software |
|---|---|---|---|---|
| Work for a picture, the median | 2.30 -> 2.09 | 3.59 -> 3.28 | 1.64 -> 1.31 | 6.17 -> 4.78 |
| 99 of 100 pictures take less than | 6.7 -> 4.4 | 5.1 -> 4.8 | 12.4 -> 7.5 | 8.8 -> 8.2 |
| From a teleport to the whole map | 331 -> 133 | 105 -> 96 | | |

The longest frame with WebGL 2, in the seconds after a teleport: 26.3 -> 15.0. v4 draws 50 pictures a second at most.

## The rules

1. **The modules are in layers, and GameCore is the layer that coordinates them.** A module is one struct and plain
   functions. It calls nobody back, is given no table of functions to call up with, and starts no work. What it has to
   say it returns, or it is asked. What concerns several modules is GameCore's to decide.

   **A module that needs something done asks for it with data.** GameCore takes its requests one by one
   (`Session_TakeEvent`, `Scene_NextRequest`, `MapLoading_NextRequest`, `Title_NextRequest`), does each, and hands the
   result back. A request has plain values in it, and ids that mean nothing to the module. So every call goes down, and
   the order of things is read in one place.

   Three pieces of v3 need an answer in the middle of a call, and ask GameCore through a function: a script
   (`GameCore_HandleScriptRequest`), a plugin (`struct ToriRS_PluginEngine`), and the walk over the component tree
   (`GameCore_AnswerTreeRequest`). There are no others. The platform hands in two functions that do no IO: the clock,
   and the makers of vertices.

   **A module uses few others,** so that it can be read and tested by itself. A lower module is used where that is simpler
   than a request. What has state of its own is a module; a calculation without state may be called by anyone.

   What a module has inside is its own. GameCore asks and changes the components through `interface/*.h`, not by a
   `UITree_` function of v3's, the world through `world/*.h`, what the player has through `playerdata/*.h`, and what the
   player has set through `settings/*.h`; what those find is handed out as `const`. v3's own code that wants the whole
   tree or the whole world is handed it (`Interface_GetTree`, `GameWorld_GetV3World`, `PlayerData_GetV3Data`).
   `make check` refuses these calls elsewhere; the few exceptions are in `tools/boundaries.py`, each with its reason.
2. **Who changes something calls one GameCore function, and that function tells whom it concerns, there and then.**
   Nothing finds a change by comparing with what was.
3. **What takes time is a Task** (v3's `struct ToriRS_Task`). It has no guarantee of when it ends, but every Task that can
   go on has at least one turn in every frame; one that waits is left alone until its answer is here. A Task cannot be
   interrupted, so its pieces are small: 1 ms or less.

   What must be done before the picture runs on the **main strand**: packets, scripts, "put the new map in". Only the
   main strand changes the game.

   Long work is sent away as a parcel of bytes (`worker/kinds.h`), to the background thread if this run has one, else it
   is done here in pieces. The Task does not know which.

   A Task never calls anybody for IO. It puts a request into the queue and sleeps until the answer is here. **Think of
   the browser:** there no request is answered before everything has returned to the page's event loop, and answers come
   frames later and in another order. Nothing may count on an answer when the platform has had its turn
   (`test/late_io_test.c`; many tests also run with `V4_LATE_IO=1`).
4. **Nothing on the main strand waits.** To show an asset, lock its id and go on; it is loaded later, and until then the
   old one is drawn, or nothing. To compute with something, have it in memory since startup.
5. **World owns every entity** and names it by an EntityId that is never used again. Everyone else keeps ids, no pointers.
6. **A function's name says what it does:** a verb and what it acts on, in the words that are used everywhere here
   (packet, Task, frame, map, model). A question reads as one: `Scene_IsMissing`, `Session_IsInGame`. `make check`
   refuses names that say nothing.
7. **`platform/` alone names an operating system, a window, a file, a socket or a renderer,** and it alone calls the GPU.
   The game hands it data, of two sorts (`scene/commands.h`). What a Task waits for is a request in the queue: "put this
   onto the GPU", a piece at a time. What nobody waits for is a command in a buffer: a zone is shown or released, somebody
   has moved, a sound plays.
8. **The game calls no function of the platform that does IO or can wait.** What the platform knows it tells
   (`struct PlatformFeatures`, `GameCore_SetMemoryUsed`). What the game wants of it is data that the platform takes: the
   queue, the picture, `GameCore_TakePageToOpen`. `make check` refuses v3's executor everywhere outside `platform/`.

   The files that say what this client is, the manifest and RevConfig, are loaded by the platform before there is a game
   (`Revision_Load`). After that the Revision is only read. The two parts of it that a plugin may change while the client
   runs are the game's own copy, `GameCore.rules`.

The rules of the repository's `CLAUDE.md` hold too: assert what a function requires, no `switch` between `PT_BEGIN` and
`PT_END`. All memory comes from ToriMem, on the right group, and all printing goes through telemetry or the log. The code
is formatted by `python3 v4/tools/format.py [files]`; `make check` fails without it.
