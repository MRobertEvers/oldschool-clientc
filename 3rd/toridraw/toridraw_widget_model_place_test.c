/*
 * A widget model's vertex is drawn where the face sort judged it.
 *
 * The GPU renderers sort and cull a chat head's faces by whole-pixel positions
 * worked out in integers, then hand the triangles over in floats. When the two
 * disagreed by a fraction of a pixel, a sliver culled as flat left a hole
 * between its neighbours and the chatbox showed through the npc's face.
 */
#include "toridraw_model_sprite.h"

#include <stdint.h>
#include <stdio.h>

int
main(void)
{
    static int const zooms[] = { 1, 100, 334, 512, 1024, 4096 };
    int failed = 0;
    long checked = 0;

    /* Camera offsets and depths of interface models: heads, items, bodies. */
    for( unsigned z = 0; z < sizeof(zooms) / sizeof(zooms[0]); z++ )
        for( int depth = 51; depth < 4000; depth += 7 )
            for( int camera = -1200; camera <= 1200; camera++ )
            {
                int const sorted_at = (int)((int64_t)camera * zooms[z] / depth);
                float const drawn_at =
                    ToriDraw_WidgetModelScreenOffset((float)camera, zooms[z], (float)depth);
                checked++;
                if( drawn_at == (float)sorted_at )
                    continue;
                if( failed++ < 5 )
                    fprintf(
                        stderr,
                        "FAIL: camera %d zoom %d depth %d: sorted at %d, drawn at %f\n",
                        camera,
                        zooms[z],
                        depth,
                        sorted_at,
                        (double)drawn_at);
            }
    printf("widget_model_place_test: %ld positions, %d wrong\n", checked, failed);
    return failed ? 1 : 0;
}
