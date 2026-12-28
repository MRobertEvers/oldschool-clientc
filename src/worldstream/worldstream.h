#ifndef WORLDSTREAM_H
#define WORLDSTREAM_H

/*
 * THE WORLD STREAM: what is done next for a world rebuild, and nothing else.
 *
 * The static world comes in by ZONES of 8 x 8 tiles; a WINDOW is a square of
 * them. A rebuild first makes the window's REGION (everything the game reads
 * of it), commits it, and then streams in the zones the last window did not
 * have. This module holds what state each of those is in and says what to do
 * next. It does nothing itself: COMMANDS out, EVENTS in.
 *
 *     each frame, once the picture is out:
 *         WorldStream_Frame(ws);
 *         while( WorldStream_Next(ws, ledger, &command) )
 *             perform(&command);              at once, and wholly
 *         Ledger_Done(ledger);
 *
 * Every command has been asked of the frame's ledger (ledger/ledger.h) before
 * it is given; the caller asks nothing. The command given
 * counts as done from there on: a caller may stop asking whenever it likes, and
 * an event about it may come before the next call. There is no "part done"
 * event: only what comes back later is one -- a region or zone made, a part
 * the GPU has.
 *
 * WHO MAKES a region or a zone, a worker or steps on this thread between
 * frames, is not known here and does not matter: MAKE starts it, an event says
 * it has come. The steps of a maker on this thread are asked of the same
 * ledger by whoever runs them, after this module's commands.
 *
 * UNITS. Work that can be cut anywhere has a size in units the caller names,
 * of about equal cost (KB of the parcel, places of the region). The module
 * cuts it: a command says [from, from + amount), as much as the frame has room
 * for by what a unit has cost so far, and never more than a constant below. So
 * a slow machine is given small pieces, not none. A GPU PART cannot be cut (a
 * buffer is written once: a second write waits for the GPU): the renderer cuts
 * a zone into them, once it has it, each as near to WORLD_STREAM_PART_BYTES as
 * its models come.
 *
 * THE PACKETS that came for the window after its rebuild began are the
 * caller's to hold and to run in order, but they are as many as they are: they
 * are not part of COMMIT but follow it, cut like any other work
 * (WORLD_STREAM_PACKETS), and what comes meanwhile waits behind them.
 *
 * WHAT A PLACE SHOWS is WorldStream_Shown's answer and no one else's: the
 * version that is up, whole; until then the one before it, if that was built
 * with the same neighbours or still waits for its ring (SEAMS); else nothing.
 *
 * CARRIED. A zone both windows have goes on as it is, whatever state it is in,
 * without one command, if its map is the same (the caller's word, `same`) and
 * it was not built at a window's edge it is no longer at. One that is not begun yet
 * waits for the COMMIT.
 *
 * WHO SAYS WHAT IS CARRIED, AND UNTIL WHEN. The caller, with `same`; then this module, by
 * what the zones are when the region is made; and until the first LAND_REGION whoever
 * calls ZoneChanged. From there on it is SETTLED: the caller's region takes the zones over
 * as it is read. A place of a region is one zone of the caller's scene, and one version
 * comes onto it, so no other may be made there. What changes after that is carried all the
 * same and not once more: the window after the next one has its own.
 *
 * SEAMS. A zone at a window's edge is built without the neighbours beyond, so
 * its ground, blend and light stop short there. Once it is inside, its old
 * version does not meet a new one beside it: all such zones of a window, and
 * the zones beside them that show nothing, are shown in one SHOW.
 *
 * SUPERSEDED. A window wanted while the last one still streams takes over when
 * its region is made: what both have is carried in whatever state it is in,
 * the rest is let go. Zones the new window will not have are no longer begun.
 * Zones are begun as soon as the region is made, and landed once it is
 * committed.
 *
 * MEMORY, of what the game has of a zone: its elements and models, counted by
 * the bytes it takes on a GPU, as its maker gives them. Never two worlds: all the zones there are
 * -- shown, made, being made, and shown no more but not freed -- take no more than one picture did
 * (this window's, or the one before until this is whole) and WorldStreamLimits::ahead_bytes. So
 * after a commit what no picture shows is freed before more is made than fits beside it. A zone
 * being made counts as the last ones came to on the average: what comes may be more. The zones that
 * wait for a seam may go over it, once nothing is left to free. GPU memory is the renderer's. It is
 * told which window is live and keeps what it holds until it needs the room: FREE says nothing of a
 * buffer.
 * A caller with no room for a region beside the one in use says so (WorldStreamLimits::alone):
 * then the window in use goes first, whole, and the next is made when nothing of it is left.
 *
 * Uses src/ledger and the C library. No clock, no allocation, no statics: the
 * state is one block of the caller's (WorldStream_Bytes). One thread.
 * `make -C src check-worldstream-module`; the simulation is
 * worldstream/test/worldstream_sim.c.
 */

#include "ledger/ledger.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* No zone, no region. */
#define WORLD_STREAM_NONE 0u

/* The largest window, in zones along an edge. */
#define WORLD_STREAM_SIDE_MAX 64

/* The largest unit of each sort. A model is never in two parts, so one alone may
 * be over WORLD_STREAM_PART_BYTES; never over WORLD_STREAM_PART_VERTICES, which
 * trips an assert. A part of 128 KB is the largest that still fits eight times over in
 * what a frame has left on a machine four times slower at 144 Hz, or eight times
 * at 60 (test/worldstream_sim.c parts): 256 KB is a little sooner whole on a
 * fast one, and takes much longer there. */
#ifndef WORLD_STREAM_PART_BYTES
#define WORLD_STREAM_PART_BYTES (128u * 1024u)
#endif
#ifndef WORLD_STREAM_PART_VERTICES
#define WORLD_STREAM_PART_VERTICES 65536u
#endif
#define WORLD_STREAM_LAND_UNITS 64u
#define WORLD_STREAM_REGION_UNITS 1024u
#define WORLD_STREAM_BAKE_VERTICES 8192u
#define WORLD_STREAM_FREE_UNITS 256u
#define WORLD_STREAM_PACKETS_MOST 16u
/* And the smallest one worth a call, where that much is left. */
#define WORLD_STREAM_LAND_LEAST 2u
#define WORLD_STREAM_REGION_LEAST 32u
#define WORLD_STREAM_BAKE_LEAST 256u
#define WORLD_STREAM_FREE_LEAST 8u

/* A maker that ends without a result is started again, this often in all; then
 * the zone is taken for an empty one. */
#define WORLD_STREAM_TRIES 3

enum WorldStreamCommandType
{
    /* ---- the region ---- */

    /* Start making the region of `window`. */
    WORLD_STREAM_MAKE_REGION,
    /* Let that go: no event for it after this. */
    WORLD_STREAM_CANCEL_REGION,
    /* Units [from, from + amount) of `total`: the made region read into the
     * next world, beside the one in use; and everything proportional to the
     * window that the commit needs. */
    WORLD_STREAM_LAND_REGION,
    /* The next world is the world. Pointers are swapped: nothing in it follows
     * the size of the window, or how much was held for it. */
    WORLD_STREAM_COMMIT,
    /* Only with WorldStreamLimits::alone, before MAKE_REGION: the window in use (`id`,
     * `window`) is not the world any more, and there is none until the COMMIT.
     * Nothing of it is shown or read from here on; its zones and its region go by
     * FREE and FREE_REGION. */
    WORLD_STREAM_LEAVE,
    /* The first `amount` of the held packets run. None are asked for while
     * another window is wanted: they are for that one. */
    WORLD_STREAM_PACKETS,
    /* Units [from, from + amount) of a region nothing uses any more: no zone
     * is being made of it either. */
    WORLD_STREAM_FREE_REGION,

    /* ---- a zone ---- */

    WORLD_STREAM_MAKE,
    WORLD_STREAM_CANCEL,
    /* Units [from, from + amount) of `total` read onto its elements. */
    WORLD_STREAM_LAND,
    /* Vertices [from, from + amount) of part `part` made from its models: the
     * records that begin there. Only with WorldStreamLimits::bakes; one part at
     * a time, to its SEND, so one scratch is enough. */
    WORLD_STREAM_BAKE,
    /* A GPU buffer of `gpu_bytes` for part `part`: a new one, a spare one, or
     * one of a zone that is live no more, as the renderer likes. */
    WORLD_STREAM_BUFFER,
    /* Part `part` written into it, whole, once. PartUp says when it is there
     * (it may say so before the next call). */
    WORLD_STREAM_SEND,
    /* `shows[0 .. show_count)`, all in this picture or none: each now drawn,
     * and what stood in its place not. Constant work a zone: a zone's frees
     * come as FREE. */
    WORLD_STREAM_SHOW,
    /* Units [from, from + amount) of `total` of what the game has of a zone no
     * picture shows. With the last (`last`) its id is dead; the renderer may
     * hold its buffers on. */
    WORLD_STREAM_FREE,

    WORLD_STREAM_COMMAND_COUNT
};

/* A zone's version, or a region. Never the same twice in a session's length;
 * WorldStream_Slot(id) is small, for the caller's own tables. */
typedef uint32_t WorldStreamId;

struct WorldStreamWindow
{
    /* Its south-west zone (world tile >> 3), and zones along an edge. */
    int32_t base_x;
    int32_t base_z;
    int32_t side;
};

struct WorldStreamShow
{
    WorldStreamId zone;
    /* Drawn there until now, or WORLD_STREAM_NONE. */
    WorldStreamId instead_of;
};

struct WorldStreamCommand
{
    enum WorldStreamCommandType type;
    /* What the ledger was asked: enum LedgerKindId, and the amount of it. */
    int kind;
    uint32_t amount;
    uint32_t gpu_bytes;
    /* The region's id, or the zone's with where it is. */
    WorldStreamId id;
    int32_t zone_x;
    int32_t zone_z;
    struct WorldStreamWindow window; /* MAKE_REGION, MAKE: of its region */
    WorldStreamId region;            /* MAKE: the region it is a zone of */
    int part;
    uint32_t from;
    uint32_t total;
    /* The last unit of its sort for this id. */
    bool last;
    struct WorldStreamShow const* shows;
    int show_count;
};

/* What a zone sends to the GPU, a buffer each. */
struct WorldStreamPart
{
    uint32_t bytes;
    uint32_t vertices;
};

struct WorldStreamLimits
{
    /* Zones along the edge of the largest window there will be. */
    int side_max;
    /* Bytes made or being made and not shown yet, and how far all the zones
     * there are may be over one picture (MEMORY). One zone is always allowed.
     * This alone bounds how many are made at once, as
     * the ledger alone bounds how much is done: the caller has a job for each
     * zone of a window. */
    uint64_t ahead_bytes;
    /* What a zone being made is counted as, until some have come. */
    uint32_t zone_bytes_guess;
    /* Frames after the last picture that showed a zone before the game's part of
     * it is freed: 0, unless a picture reads it after it is out. */
    uint32_t free_after_frames;
    /* There is no room for a region beside the one in use (MEMORY). */
    bool alone;
    /* The renderer has its own copy of the zones (a GPU). Without it a landed
     * zone is up. This and `bakes`: of the first renderer (WorldStream_Renderer). */
    bool sends;
    /* The parts' vertices are made here from the models, before they are sent. */
    bool bakes;
};

struct WorldStreamStats
{
    int zones;
    int carried; /* of the committed window, without a command */
    int made;    /* begun for it */
    int older;   /* places that showed an older version at the commit */
    int seams;   /* of them, those shown together */
    int found;   /* those the renderer still held */
    int shown;
    uint64_t shown_bytes;
    uint64_t held_bytes; /* made and not shown, now, and the most */
    uint64_t held_bytes_max;
};

struct WorldStream;

/* ---- the state ------------------------------------------------------------- */

size_t
WorldStream_Bytes(struct WorldStreamLimits const* limits);

/* In `memory`, WorldStream_Bytes of it, aligned for any type. Freeing it is
 * the end: after WorldStream_Leave and once WorldStream_Idle, nothing is held. */
struct WorldStream*
WorldStream_Init(
    void* memory,
    struct WorldStreamLimits const* limits);

/* ---- commands --------------------------------------------------------------- */

/* A frame begins. */
void
WorldStream_Frame(struct WorldStream* ws);

/* The next thing to do that the frame has room for. */
bool
WorldStream_Next(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out);

/* ---- events ---------------------------------------------------------------- */

/* The game wants this window from now on. Returns its region's id. */
WorldStreamId
WorldStream_Want(
    struct WorldStream* ws,
    struct WorldStreamWindow window);

/* The window wanted last is not wanted any more: the one in use goes on, or
 * nothing. */
void
WorldStream_Unwant(struct WorldStream* ws);

/* `units` to read, one at least: which zones the region takes over from the one in use
 * is asked at its first LAND_REGION (CARRIED). `same`, by place of the window
 * (x + z * side), 1: its map, locs and settings are those of the window before it (the
 * one wanted last that committed); NULL: none is. Read here, not kept. */
void
WorldStream_RegionMade(
    struct WorldStream* ws,
    WorldStreamId region,
    uint32_t units,
    uint8_t const* same);

void
WorldStream_RegionFailed(
    struct WorldStream* ws,
    WorldStreamId region);

/* So many packets are held in all: said whenever that grows, and when they are
 * thrown away. What PACKETS took is taken off here. */
void
WorldStream_Held(
    struct WorldStream* ws,
    uint32_t packets);

/* `units` to read, and about what it will take on a GPU (MEMORY). A zone of
 * nothing has 0 and 0; one with 0 bytes has no parts, and none are waited for. Like any other
 * it goes by FREE. */
void
WorldStream_ZoneMade(
    struct WorldStream* ws,
    WorldStreamId zone,
    uint32_t units,
    uint32_t bytes);

/* It could not be made. True: its slot is free again, and another MAKE may come for
 * it. False: it was tried often enough, and is a zone of nothing from here on. */
bool
WorldStream_ZoneFailed(
    struct WorldStream* ws,
    WorldStreamId zone);

/* What the renderer cut it into, once it has it: after its last LAND, as soon as
 * a picture has taken it in. Nothing of it is sent before. `parts` stay where
 * they are until the zone is freed or the renderer is another (GpuLost,
 * Renderer): after either they are said again. */
void
WorldStream_Parts(
    struct WorldStream* ws,
    WorldStreamId zone,
    struct WorldStreamPart const* parts,
    int count);

/* In place of WorldStream_Parts: the renderer has every part of this version
 * already. It was live before, and nothing has needed its room since. Its map
 * is the same, it lacks no neighbour its window has, and nothing in it was
 * changed: the caller's word, as `same` is. No BAKE, BUFFER or SEND comes for
 * it, only what the game's side needs. */
void
WorldStream_PartsHeld(
    struct WorldStream* ws,
    WorldStreamId zone);

/* The renderer has part `part`: they come up in the order they were sent. */
void
WorldStream_PartUp(
    struct WorldStream* ws,
    WorldStreamId zone,
    int part);

/* In zones (world tile >> 3). */
void
WorldStream_PlayerAt(
    struct WorldStream* ws,
    int32_t zone_x,
    int32_t zone_z);

/* Which way the camera looks, any length; 0, 0: not said. What is behind it
 * comes after what is in front, but for the zones round the player. */
void
WorldStream_Facing(
    struct WorldStream* ws,
    int32_t dx,
    int32_t dz);

/* The server changed something in it: this version is not carried into another
 * window; one that is settled already (CARRIED) goes into that and into none after it. */
void
WorldStream_ZoneChanged(
    struct WorldStream* ws,
    int32_t zone_x,
    int32_t zone_z);

/* Every buffer is gone: the parts of every landed zone are to be said again, and
 * sent, nearest first; it shows nothing until it is up. */
void
WorldStream_GpuLost(struct WorldStream* ws);

/* Another renderer draws from now on: WorldStreamLimits::sends and ::bakes. With
 * a GPU as WorldStream_GpuLost; without one what has landed is up. */
void
WorldStream_Renderer(
    struct WorldStream* ws,
    bool sends,
    bool bakes);

/* No world is wanted: everything is let go, by commands. */
void
WorldStream_Leave(struct WorldStream* ws);

/* ---- answers --------------------------------------------------------------- */

/* THE ONE DECISION: the version drawn at this zone of the world, or
 * WORLD_STREAM_NONE (the owner: black for now). */
WorldStreamId
WorldStream_Shown(
    struct WorldStream const* ws,
    int32_t zone_x,
    int32_t zone_z);

/* The version that will be there when all has come. */
WorldStreamId
WorldStream_Coming(
    struct WorldStream const* ws,
    int32_t zone_x,
    int32_t zone_z);

/* Of the window whose region is made and not committed yet: what a place of it
 * has been given already (a carried zone), for LAND_REGION and COMMIT. */
WorldStreamId
WorldStream_Carried(
    struct WorldStream const* ws,
    int32_t zone_x,
    int32_t zone_z);

/* The region in use. */
WorldStreamId
WorldStream_Region(struct WorldStream const* ws);

/* The game is up to date with the wanted window: committed, no packet held. */
bool
WorldStream_Walkable(struct WorldStream const* ws);

/* The region wanted last ended without WORLD_STREAM_TRIES times: the window
 * before it stays, until another is wanted. */
bool
WorldStream_Failed(struct WorldStream const* ws);

/* The nine zones round the player show something: a picture may be drawn. */
bool
WorldStream_Near(struct WorldStream const* ws);

/* The wanted window is committed and every zone of it shown. */
bool
WorldStream_Whole(struct WorldStream const* ws);

/* Whole (or nothing wanted), and nothing left to free: no command will come
 * without an event. One comparison, for the frames when no world streams. */
bool
WorldStream_Idle(struct WorldStream const* ws);

/* Below WorldStream_Slots: an index for a table beside this one. */
int
WorldStream_Slot(WorldStreamId id);

int
WorldStream_Slots(struct WorldStream const* ws);

struct WorldStreamStats
WorldStream_Stats(struct WorldStream const* ws);

char const*
WorldStream_CommandName(enum WorldStreamCommandType type);

#endif
