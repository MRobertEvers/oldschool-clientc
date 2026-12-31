# The v4 client

Built beside v3. It links v3's modules unchanged (`v3_lib.mk`) and replaces `src/app` and `src/main`.
The design is `build/v4_plan_private/pass3/factory.html`, tab "Revision 5"; the steps are under
"Build order" there. The first try is in `build/v4_first_try` (its `FINDINGS.md` is worth reading).

    make -C v4 -j8 B=mine              v4/build/mine/torirs4
    make -C v4 -j8 B=mine test-x       one test (v4/test/x_test.c)
    make -C v4 -j8 B=mine MODS="timing" test-frame_tier     compile only those directories
    make -C v4 check                   the rules below that a machine can check

## The rules

1. **The modules are in layers, and GameCore is the layer that coordinates them.** From below
   (`tools/layers.py`; checked by the includes, and by what the compiled files call):

        platform/      the machine: window, files, sockets, renderers
        game/          GameCore: owns every module, and says who does what, and when
        interface painter worldbuilder sound minimap overlays worldmap maploading title plugins
        world scene scripts
        scheduler configs session
        timing device worker revision compare

   A module may call those in a lower layer, never one beside or above it. It is one struct and plain
   functions, calls nobody back, is given no table of functions to call up with, and starts no
   work. What it has to say it returns, or it is asked. (Scene tells the renderer and the mixer: the
   one exception.) What concerns several modules is GameCore's to decide: no module coordinates.
   **A module that needs something done asks for it with data:** GameCore takes its requests one by
   one (`Session_TakeEvent`, `Scene_NextLoad`, `MapLoading_NextRequest`, `Title_NextRequest`), does
   each, and hands the result back. A request has plain values in it, and ids that mean nothing to the
   module. So every call goes from GameCore to a module, and the order of things is read in one place.
   **It uses few others,** so that it can be read and tested by itself; `make -C v4 dependencies`
   counts what each one needs. A lower module is used where that is simpler than a request.
   What has state of its own is a module; a module that holds several of those and coordinates them is
   a second GameCore. The coordinating is written in `game/`, and the systems stand side by side
   (`game/camera.c`: the server's camera and the player's). A calculation without state may be
   called by anyone.
   What a module has inside is its own. The interface's components are v3's tree, and GameCore asks and
   changes them through `interface/*.h`, never by a `UITree_` function; only v3's own code that wants all
   of the tree is handed it (`Interface_Tree`). (`game/click.c`, `menu.c` and `pointer_input.c` still name
   some: they are to be a module.)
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
4. **Nothing on the main strand waits.** To show an asset, lock its id and go on; it is filled later,
   and until then the old one is drawn, or nothing. To compute with something, have it in memory
   since startup.
5. **World owns every entity** and names it by an EntityId that is never used again. Everyone else
   keeps ids, no pointers.
6. **A function's name says what it does:** a verb and what it acts on, in the words that everybody
   here uses (packet, Task, frame, map, model). `GameCore_RunUntilDeadline`, `handle_phone_events`; not
   "GoesOn", "be_a_phone". A question reads as one: `Scene_IsMissing`, `Session_IsInGame`.
7. **`platform/` alone names an operating system, a window, a file, a socket or a renderer.**

And the repository's `CLAUDE.md`: assert contracts, no `switch` between PT_BEGIN and PT_END, all
memory from ToriMem on the right group, all printing through telemetry or the log.

The code is formatted by the repository's `.clang-format`: `v4/tools/format.py [files]` after every edit;
`make -C v4 check` fails without it.
