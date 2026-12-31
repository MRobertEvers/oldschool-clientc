/* The loading box (game/loading_box.c), in the real client and by the clock: a teleport on this
 * machine shows none, and on one that is thirty times slower it lies over the map before until
 * what is near is there. (Files that never come: fetch_test.c.) */
#include "client_run.h"

#define RECORDING "idx4684.bin"

enum
{
    TELEPORT = 525, /* the server tick */
    CORNER = 6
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

/* From a teleport to where nothing is on its way. Returns the boxes that there were: one for a map
 * at most, for he may walk on meanwhile, to what is not there yet either. */
static int
teleport(
    struct Renderer const* renderer,
    int slower)
{
    struct Run r;
    bool was = false;
    bool asked = false;
    int boxes = 0;
    uint64_t maps = 0;

    open_client(&r, RECORDING, renderer);
    r.config.game.frame_locked = false;
    r.config.slower = slower;
    r.config.replay_from = TELEPORT - 3;
    begin_client(&r);
    while( PlatformX_IsRunning(r.px) && !(asked && !r.core->world_windows[WORLDVIEW_ROOT]) )
    {
        bool is;

        PlatformX_SetFastForward(r.px, GameCore_ServerTickCount(r.core) < r.config.replay_from);
        (void)frame(&r);
        if( GameCore_ServerTickCount(r.core) < r.config.replay_from )
        {
            maps = r.core->windows_shelved;
            continue;
        }
        asked |= r.core->world_windows[WORLDVIEW_ROOT] != NULL;
        is = r.core->loading_box.shown;
        if( is && !was )
        {
            int* const pixels = photograph(&r, renderer);

            boxes++;
            keep(renderer->name, pixels);
            CHECK(r.core->picture.world, "the map before is drawn");
            CHECK(is_there(&r, pixels), "%s: and the box over it", renderer->name);
            ToriMem_Free(ToriMem_Process(), pixels);
        }
        was = is;
    }
    maps = r.core->windows_shelved - maps;
    CHECK(asked && maps > 0, "%d maps were wanted", (int)maps);
    CHECK(boxes <= (int)maps, "%d boxes", boxes);
    CHECK(!was, "and at its end there is no box");
    close_client(&r);
    return boxes;
}

int
main(void)
{
    begin_client_test();
    CHECK(teleport(&Renderer_GL3, 1) == 0, "no box on this machine");
    CHECK(teleport(&Renderer_GL3, 30) > 0, "one on a slow machine");
    CHECK(teleport(&Renderer_Soft, 30) > 0, "and by the software renderer");
    end_client_test();
    printf("loading_box: PASS\n");
    return 0;
}
