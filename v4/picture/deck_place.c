#include "picture/deck_place.h"

#include "toridraw.h"

struct ToriDraw_Position
PictureDeck_TransformPosition(
    struct PictureDeck const* deck,
    struct ToriDraw_Position const* place)
{
    int const turn_cos = ToriDraw_Cos(deck->yaw);
    int const turn_sin = ToriDraw_Sin(deck->yaw);
    int const x = place->x - deck->origin_x;
    int const z = place->z - deck->origin_z;
    struct ToriDraw_Position out = *place;

    out.x = deck->x + ((x * turn_cos + z * turn_sin) >> 16);
    out.y = deck->y + (int)((float)place->y * deck->height_scale);
    out.z = deck->z + ((z * turn_cos - x * turn_sin) >> 16);
    out.yaw = (place->yaw + deck->yaw) & 0x7ff;
    return out;
}
