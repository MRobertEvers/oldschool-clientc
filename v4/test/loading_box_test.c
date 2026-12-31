/* The loading box (game/loading_box.c), in the real client and by the clock: a teleport on this
 * machine shows none, and on one that is thirty times slower it lies over the map before until
 * what is near is there. (Files that never come: fetch_test.c.) The new map is in before anything
 * of it can be seen: until then the last picture of the old world stands (hold_world in paint.c).
 */
#include "client_run.h"
#include "game/world_changes.h"

#define RECORDING "idx4684.bin"

enum
{
    TELEPORT = 525, /* the server tick */
    CORNER = 6,
    /* of the world, where neither the box nor the interface lies over it */
    OPEN_WIDTH = 370,
    OPEN_TOP = 40,
    OPEN_BOTTOM = 330
};

/* A black box with a white edge, and words in it. */
static bool
is_there(
    struct Run const* r,
    int const* pixels)
{
    struct UITreeEmitBuffer const* const list = &r->core->loading_box.list;
    struct UITreeEmitDesc const* const box = list->cmds + list->count - 3;
    int edge = 0;
    int white = 0;
    int black = 0;

    for( int x = box->x; x < box->x + box->w; x++ )
        edge += (pixels[box->y * WIDTH + x] & 0xffffff) == 0xffffff;
    for( int y = box->y + 1; y < box->y + box->h - 1; y++ )
        for( int x = box->x + 1; x < box->x + box->w - 1; x++ )
        {
            white += (pixels[y * WIDTH + x] & 0xffffff) == 0xffffff;
            black += (pixels[y * WIDTH + x] & 0xffffff) == 0;
        }
    printf(
        "     at %d,%d, %dx%d: %d of the edge, %d of the words\n",
        box->x,
        box->y,
        box->w,
        box->h,
        edge,
        white);
    return box->x == CORNER && box->y == CORNER && edge >= box->w - 1 && white > 100 &&
           white + black == (box->w - 2) * (box->h - 2);
}

/* For whoever wants to look at it: SHOTS=<directory>. */
static void
keep(
    char const* name,
    int const* pixels)
{
    char path[512];
    FILE* file;

    if( !getenv("SHOTS") )
        return;
    snprintf(path, sizeof(path), "%s/box_%s.argb", getenv("SHOTS"), name);
    file = fopen(path, "wb");
    CHECK(file, "%s", path);
    (void)fwrite(pixels, sizeof(*pixels), WIDTH * HEIGHT, file);
    fclose(file);
}

/* In percent of the world's place: how much is another colour. `b` NULL: how much is not black. */
static int
unlike_in_world(
    int const* a,
    int const* b)
{
    int count = 0;

    for( int y = OPEN_TOP; y < OPEN_BOTTOM; y++ )
        for( int x = 0; x < OPEN_WIDTH; x++ )
            count += ((a[y * WIDTH + x] ^ (b ? b[y * WIDTH + x] : 0)) & 0xffffff) != 0;
    return count * 100 / (OPEN_WIDTH * (OPEN_BOTTOM - OPEN_TOP));
}

/* `last`: of the old map. The renderer that keeps no picture shows none. */
static void
check_held(
    struct Run const* r,
    struct Renderer const* renderer,
    int const* last,
    int held)
{
    int* const pixels = photograph(r, renderer);
    bool const keeps = renderer != &Renderer_Soft;
    int const other = unlike_in_world(pixels, keeps ? last : NULL);

    if( held == 0 )
        keep(keeps ? "held" : "held_soft", pixels);
    /* The interface over it goes on, and in the old world somebody has walked since it was kept. */
    CHECK(
        other < 10,
        "%s: the new map is in, and nothing of it is there: %d %% of the view is %s",
        renderer->name,
        other,
        keeps ? "not as it was" : "not black");
    ToriMem_Free(ToriMem_Process(), pixels);
}

/* `turns`: the camera, all the time. From a teleport to where nothing is on its way. Returns the
 * boxes that there were: one for a map at most, for he may walk on meanwhile, to what is not there
 * yet either. */
static int
teleport(
    struct Renderer const* renderer,
    int slower,
    bool turns)
{
    struct Run r;
    bool was = false;
    bool asked = false;
    int boxes = 0;
    int held = 0;
    uint64_t held_map = 0;
    int* last = NULL; /* picture of the old map */
    uint64_t maps = 0;

    open_client(&r, RECORDING, renderer);
    r.config.game.frame_locked = false;
    r.config.clock_divisor = slower;
    r.config.game.camera_turns_always = turns;
    r.config.replay_from = TELEPORT - 3;
    begin_client(&r);
    while( PlatformX_IsRunning(r.px) && !(asked && !r.core->map_tasks[WORLDVIEW_ROOT]) )
    {
        bool is;

        PlatformX_SetFastForward(r.px, GameCore_ServerTickCount(r.core) < r.config.replay_from);
        (void)frame(&r);
        if( GameCore_ServerTickCount(r.core) < r.config.replay_from )
        {
            maps = r.core->map_loading.map_count;
            continue;
        }
        asked |= r.core->map_tasks[WORLDVIEW_ROOT] != NULL;
        if( GameCore_IsWorldHidden(r.core) )
        {
            CHECK(!r.core->picture.world_order, "nothing of the new map is drawn");
            /* The first one. Later a script may darken the world meanwhile. */
            if( held == 0 )
                held_map = r.core->map_loading.views[WORLDVIEW_ROOT].current_number;
            if( held_map == r.core->map_loading.views[WORLDVIEW_ROOT].current_number )
                check_held(&r, renderer, last, held++);
        }
        else if( GameWorld_GetRequestedMap(r.core->world, WORLDVIEW_ROOT) )
        {
            ToriMem_Free(ToriMem_Process(), last);
            last = photograph(&r, renderer);
        }
        is = r.core->loading_box.shown;
        if( is && !was )
        {
            int* const pixels = photograph(&r, renderer);

            boxes++;
            keep(renderer->name, pixels);
            CHECK(r.core->picture.world_order || held > 0, "the map before is seen");
            CHECK(is_there(&r, pixels), "%s: and the box over it", renderer->name);
            ToriMem_Free(ToriMem_Process(), pixels);
        }
        was = is;
    }
    maps = r.core->map_loading.map_count - maps;
    CHECK(asked && maps > 0, "%d maps were wanted", (int)maps);
    CHECK(boxes <= (int)maps, "%d boxes", boxes);
    CHECK(!was, "and at its end there is no box");
    /* This machine may have the new map's near part within one frame. */
    CHECK(held > 0 || slower == 1, "the old world stood for %d pictures without one", held);
    ToriMem_Free(ToriMem_Process(), last);
    close_client(&r);
    return boxes;
}

int
main(void)
{
    begin_client_test();
    CHECK(teleport(&Renderer_GL3, 1, false) == 0, "no box on this machine");
    CHECK(teleport(&Renderer_GL3, 30, false) > 0, "one on a slow machine");
    CHECK(teleport(&Renderer_GL3, 30, true) > 0, "and while the camera is turned");
    CHECK(teleport(&Renderer_Soft, 30, false) > 0, "and by the software renderer");
    end_client_test();
    printf("loading_box: PASS\n");
    return 0;
}
