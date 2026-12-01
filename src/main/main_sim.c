#include "main/main_internal.h"

/* Render one frame into a BMP for the CS2 harness. Same path TORIRS_EXIT_BMP
 * uses, so a harness frame and an exit frame are the same picture. */
void
harness_shot(
    void* user,
    char const* path)
{
    struct App* app = (struct App*)user;
    int* pixels = (int*)ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
    assert(pixels);
    App_Render(app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    bmp_write_file(path, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    ToriMem_Free(ToriMem_Process(), pixels);
}

/* Run the script the CS2 harness posted: the main queue's one drain. */
void
harness_drain(void* user)
{
    struct App* app = (struct App*)user;
    assert(app);
    (void)App_DrainMain(app, 0);
}

struct MainHarness main_harness = {
    .sim_pixels = NULL,
    .sim_pixel_count = 0,
    .sim_sound_id = -1,
    .sim_song_id = -1,
    .sim_jingle_id = -1,
    .sim_sound_loops = 1,
    .sim_openmain = -1,
    .sim_openside = -1,
    .sim_openchat = -1,
};

void
sim_render_frame(struct App* app)
{
    size_t const want = (size_t)UITREE_LAYOUT_ROOT_W * (size_t)UITREE_LAYOUT_ROOT_H;

    /* Reallocated on growth: the canvas is no longer fixed for the life of the
     * process, and App_Render writes exactly want ints. */
    if( !main_harness.sim_pixels || main_harness.sim_pixel_count < want )
    {
        int* grown = ToriMem_Realloc(ToriMem_Process(), main_harness.sim_pixels, want * sizeof(int));
        assert(grown);
        main_harness.sim_pixels = grown;
        main_harness.sim_pixel_count = want;
    }
    App_Render(app, main_harness.sim_pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
}

struct MainQuestVerdict main_quest;

