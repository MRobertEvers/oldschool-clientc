# The v4 client

Built beside v3. It links v3's modules unchanged (`v3_lib.mk`) and replaces `src/app` and `src/main`.
The design is `build/v4_plan_private/pass3/factory.html`, tab "Revision 5"; the steps are under
"Build order" there. The first try is in `build/v4_first_try` (its `FINDINGS.md` is worth reading).

    make -C v4 -j8 B=mine              v4/build/mine/torirs4
    make -C v4 -j8 B=mine test-x       one test (v4/test/x_test.c)
    make -C v4 -j8 B=mine MODS="timing" test-frame_tier     compile only those directories
    make -C v4 check                   the rules below that a machine can check
    make -C v4 B=mine uncalled         what v3's app called of the kept files and nobody calls now, if it is new:
                                       look at what that call did (tools/uncalled.py)

## The main loop

It is this, once a frame, on every platform (`platform/main.c`; `game/game_core.h`):

    while( GameCore_Step(core, io, ...) )
        PlatformX_PumpIO(px, io);
    PlatformX_PresentPicture(px, GameCore_GetPicture(core));
    /* Tasks until the next frame, in the same shape: while( GameCore_RunUntilDeadline(core, io, ...) ) ... */
    PlatformX_WaitUntil(px, next_frame);

`io` is the queue of requests (`scheduler/io_queue.h`) and nothing else. The game writes into it what it
wants, and returns; the platform does what it can, and returns; the game reads what is done, and goes on
where it was. `true`: there is something new in the queue that is wanted for this picture. `false`: the
picture is made, with what has come by then.

## The rules

1. **The modules are in layers, and GameCore is the layer that coordinates them.** From below
   (`tools/layers.py`; checked by the includes, and by what the compiled files call):

        platform/      the machine: window, files, sockets, renderers
        game/          GameCore: owns every module, and says who does what, and when
        duelisteners pluginsnapshots pointer
        interface actors chat gameframe painter worldbuilder sound minimap overlays worldmap sailing maploading
        title settingspickers recipes plugins pluginobjects pluginwindow
        world scene modelbuilder scripts conditions plugindrawing
        scheduler configs session mapmaking
        timing camera device canvas phone worker revision

   A module may call those in a lower layer, never one beside or above it. It is one struct and plain
   functions, calls nobody back, is given no table of functions to call up with, and starts no
   work. What it has to say it returns, or it is asked. What concerns several modules is GameCore's
   to decide: no module coordinates.
   **A module that needs something done asks for it with data:** GameCore takes its requests one by
   one (`Session_TakeEvent`, `Scene_NextRequest`, `MapLoading_NextRequest`, `Title_NextRequest`), does
   each, and hands the result back. A request has plain values in it, and ids that mean nothing to the
   module. So every call goes from GameCore to a module, and the order of things is read in one place.
   **It uses few others,** so that it can be read and tested by itself; `make -C v4 dependencies`
   counts what each one needs. A lower module is used where that is simpler than a request.
   What has state of its own is a module; a module that holds several of those and coordinates them is
   a second GameCore. The coordinating is written in `game/`, and the systems stand side by side
   (`game/camera.c`: the server's camera and the player's; the arithmetic of both is in `camera/`). A
   calculation without state may be called by anyone.
   What a module has inside is its own. The interface's components are v3's tree, and GameCore asks and
   changes them through `interface/*.h`, never by a `UITree_` function; only v3's own code that wants all
   of the tree is handed it (`Interface_GetTree`).
   The same holds for World: v3's functions of the world are called in `world/` alone, and what they
   find is handed out as `const`; who wants a change calls the function of World that makes it
   (`world/entities.h`, `ground.h`, `actor_changes.h`, `items.h`, `effects.h`, `boats.h`). v3's own code
   that wants all of it is handed it (`GameWorld_GetV3World`). `tools/boundaries.py` has who may do what.
   Of v3 it names only the parts that are its own (`tools/boundaries.py`, checked): not by an
   include, not by a `struct X;`. What it needs of somebody else's, GameCore hands it as plain
   values or in a small struct in the module's own words (`struct CameraRules`).
2. **Who changes something calls one GameCore function, and that function tells whom it concerns,
   there and then.** Nothing finds a change by comparing with what was.
3. **What takes time is a Task**, v3's `struct ToriRS_Task`. A Task has no guarantee of when it
   ends, but every Task that can go on has at least one turn in every frame. One that waits is left
   alone until what it waits for is here. So a Task's pieces are small: 1 ms or less. What must be done before the picture runs on the MAIN STRAND: packets,
   scripts, "put the new map in". Only the main strand changes the game.
   What takes long the Task sends away as a parcel (`worker/kinds.h`) and sleeps until the answer is
   here: to the background thread, if this run has one (`platform/worker.h`), else it is done here,
   in pieces. The Task does not know which. Only the software renderer uses that thread otherwise.
   **A Task never calls anybody for IO.** It puts a request into the queue and sleeps until the answer is
   here. (The owner: "GameCore should NEVER be using a callback to make blocking io calls, that is a
   massive violation of the entire philosophy of the cooperative multitasking design. IO is only done by
   the game by putting the request into the IO Queue, and if it needs to resolve that now, it should yield
   up to the platform, let the platform pump, then continue.") What v3 has no kind for is a kind of v4's own
   in the same queue (`enum IoV4Kind`): there is no second way.
   **Whoever writes a Task or the scheduler thinks of the browser.** There no request is answered before
   everything has returned to the page's event loop; answers come frames later and not in their order, and
   the loop cannot sleep. So nothing may count on an answer when the platform has had its turn
   (`test/late_io_test.c`; any test with `V4_LATE_IO=1`).
4. **Nothing on the main strand waits.** To show an asset, lock its id and go on; it is filled later,
   and until then the old one is drawn, or nothing. To compute with something, have it in memory
   since startup.
5. **World owns every entity** and names it by an EntityId that is never used again. Everyone else
   keeps ids, no pointers.
6. **A function's name says what it does:** a verb and what it acts on, in the words that everybody
   here uses (packet, Task, frame, map, model). `GameCore_RunUntilDeadline`, `handle_phone_events`; not
   "GoesOn", "be_a_phone". A question reads as one: `Scene_IsMissing`, `Session_IsInGame`.
7. **`platform/` alone names an operating system, a window, a file, a socket or a renderer.** It alone
   calls the GPU: in DrawFrame, and when it does what is in the queue. The game hands it data, and
   there are two sorts (`scene/commands.h`). What a Task waits for is a request in the queue: "put
   this onto the GPU", a piece at a time, with its vertices made. What nobody waits for is a command
   in a buffer: a zone is shown or dropped, somebody has moved, a sound plays. The platform reads
   those each time that it has its turn, whether it draws or not.
8. **The game calls no function of the platform that does IO or can wait**, and `struct GameHost` hands it
   none (`tools/check_v4.py` refuses a new one). What the platform knows it tells (`PlatformFeatures`,
   `GameCore_SetMemoryUsed`); what the game wants of it is data that the platform takes: the queue, the
   picture, `GameCore_TakePageToOpen`. The platform is yielded to several times a frame, until the time is
   out or there is nothing to do.
   **The files that say what this client is are the platform's to load**, before there is a game: the
   manifest and RevConfig (`Revision_Load`, called in `platform/config.c`). v3's readers take a path, so
   `revision/revision.c` alone may call them (`tools/check_v4.py`), and what the game wants of these files
   is a field of the Revision. The game has it to read, `struct Revision const*`; the two parts that a
   plugin may change while it runs are the game's own copy, `GameCore.rules`.

And the repository's `CLAUDE.md`: assert contracts, no `switch` between PT_BEGIN and PT_END, all
memory from ToriMem on the right group, all printing through telemetry or the log.

The code is formatted by the repository's `.clang-format`: `v4/tools/format.py [files]` after every edit;
`make -C v4 check` fails without it.
