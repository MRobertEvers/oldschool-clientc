/*
 * What of a CPU atlas its texture has to be sent (core/trspk_atlas.h): the
 * rectangle written since the last upload, and, to a texture made anew, all
 * that was ever written and nothing else.
 */
#include "core/trspk_atlas.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int failures;

static void
check_dirty(
    struct TRSPK_Atlas const* atlas,
    uint32_t x,
    uint32_t y,
    uint32_t w,
    uint32_t h,
    char const* what)
{
    struct TRSPK_AtlasDirtyRect rect = { 0, 0, 0, 0 };
    bool const dirty = trspk_atlas_get_dirty_rect(atlas, &rect);
    if( dirty == (w > 0u) && rect.x == x && rect.y == y && rect.w == w && rect.h == h )
        return;
    failures++;
    printf("FAIL %s: %u,%u %ux%u, not %u,%u %ux%u\n", what, rect.x, rect.y, rect.w, rect.h, x, y, w, h);
}

int
main(void)
{
    static uint8_t tile[128 * 128 * 4];
    struct TRSPK_Atlas atlas;

    memset(&atlas, 0, sizeof(atlas));
    if( !trspk_atlas_init_grid(&atlas, 2048u, 2048u, 128u, 128u, 4u) )
        return 1;
    check_dirty(&atlas, 0, 0, 0, 0, "an atlas starts with nothing to send");
    trspk_atlas_texture_lost(&atlas);
    check_dirty(&atlas, 0, 0, 0, 0, "nor has a texture made anew");
    (void)trspk_atlas_update_rect(&atlas, 128u, 0u, tile, 128u * 4u, 128u, 128u);
    check_dirty(&atlas, 128, 0, 128, 128, "one tile");
    (void)trspk_atlas_update_rect(&atlas, 384u, 128u, tile, 128u * 4u, 128u, 128u);
    check_dirty(&atlas, 128, 0, 384, 256, "two, their bounds");
    trspk_atlas_clear_dirty(&atlas);
    check_dirty(&atlas, 0, 0, 0, 0, "sent");
    (void)trspk_atlas_clear_rect(&atlas, 384u, 128u, 128u, 128u);
    check_dirty(&atlas, 384, 128, 128, 128, "a tile cleared");
    trspk_atlas_clear_dirty(&atlas);
    trspk_atlas_texture_lost(&atlas);
    check_dirty(&atlas, 128, 0, 384, 256, "a lost texture is owed all that was written");
    trspk_atlas_release_pixels(&atlas);
    trspk_atlas_texture_lost(&atlas);
    check_dirty(&atlas, 0, 0, 0, 0, "with no copy there is nothing to send");
    trspk_atlas_free(&atlas);
    printf("trspk_atlas_test: %s\n", failures ? "FAILED" : "all passed");
    return failures != 0;
}
