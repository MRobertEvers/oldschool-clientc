#ifndef TRSPK_HOST_H
#define TRSPK_HOST_H

/*
 * WHAT THE GAME ASKS OF THE RENDERER'S ZONES. It decides what goes to the GPU
 * next (src/worldstream), and nothing of a zone is baked or sent unasked: no lane
 * and no graphics API is seen here, and nothing is asked of a ledger. The
 * renderer meant is the one that took the scene's events last
 * (trspk_bake_host_use). Between pictures, on the thread that draws.
 *
 * A ZONE is named as the scene's events name it (render/torirs_render.h): its
 * place in the world and its tag. The renderer has it from the frame that took
 * its ZONE_END or ZONE_KEEP, drawn or not.
 *
 * A PART is a run of its records, one buffer, written once. A record is never
 * in two, so a model larger than a part is a part of its own.
 *
 *     trspk_host_zone_parts    what it was cut into; or it is held already
 *     for each part:           bake, from 0 to its vertices; buffer; send
 *
 * One part at a time, to its send: there is one scratch.
 *
 * GPU MEMORY. A zone is BOUND from its ZONE_BEGIN or ZONE_KEEP to its
 * ZONE_UNBIND or ZONE_DROP: the game has elements for it. A bound zone is
 * never evicted. An unbound one keeps its buffers until a part needs the room;
 * then those that were dropped go first, and then the farthest from the player,
 * but never one that a frame in flight may read.
 */

#include <stdbool.h>
#include <stdint.h>

struct TRSPK_ZonePart
{
    uint32_t bytes;
    uint32_t vertices;
};

/* The renderer keeps zones on a GPU. False before one took the scene's events. */
bool
trspk_host_streams(void);

/* So often has every buffer been lost, or the renderer been another. */
uint32_t
trspk_host_losses(void);

/* The player's zone, when it changes: what "the farthest" is measured from. */
void
trspk_host_player(
    int zone_x,
    int zone_z);

/* What the zone was cut into, *out_parts of so many; -1: no picture has taken
 * it yet. They stay where they are until it goes, or everything is lost. */
int
trspk_host_zone_parts(
    int zone_x,
    int zone_z,
    uint32_t tag,
    struct TRSPK_ZonePart const** out_parts);

/* The renderer has it, bound, and every part of it is up. */
bool
trspk_host_zone_held(
    int zone_x,
    int zone_z,
    uint32_t tag);

/* An unbound zone is wanted again. True: it is here, whole, and stays until its
 * ZONE_KEEP or ZONE_UNBIND; no part of it is to be sent, though
 * trspk_host_zone_held is false until a picture has taken the ZONE_KEEP. False:
 * it was evicted, dropped, or lost with the GPU, or no picture has taken its
 * ZONE_UNBIND yet. */
bool
trspk_host_zone_claim(
    int zone_x,
    int zone_z,
    uint32_t tag);

struct ToriDraw_Scene;

/* The records of elements that lose their model, or get another, in what the scene still has to
 * tell the renderer (MODEL_UNLOAD, MODEL_LOAD): hidden now, as they are when it is told. The scene
 * lets go of a model at once and the renderer hears of it with the next picture; a part baked in
 * between would read it. To be called before trspk_host_zone_bake. */
void
trspk_host_hide_changed(struct ToriDraw_Scene* scene);

/* The records that begin in vertices [from, from + amount) of the part, made. It reads the models
 * of those that are not hidden. */
void
trspk_host_zone_bake(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part,
    uint32_t from,
    uint32_t amount);

/* A buffer for it: a spare one, a new one, or an evicted zone's. False: the GPU
 * refused; ask again later. */
bool
trspk_host_zone_buffer(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part);

/* The baked part into its buffer, whole. True: it is up (every graphics API
 * here draws what it is given in the order it is given). False: there is no
 * surface to send to; ask again later. */
bool
trspk_host_zone_send(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part);

#endif
