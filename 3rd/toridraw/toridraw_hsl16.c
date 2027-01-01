#include "toridraw_hsl16.h"
#include "toridraw_brightness.h"

#include "graphics/shared_tables.h"

void
ToriDraw_InitHsl16(void)
{
    /* A client that starts again in the same process, and has not read its
     * settings yet. */
    if( !ToriDraw_IsBrightnessDefault() )
        (void)ToriDraw_SetBrightness(TORIDRAW_BRIGHTNESS_DEFAULT);
    init_hsl16_to_pixel_table();
}
