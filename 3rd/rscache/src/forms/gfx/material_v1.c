/*
 * material_v1 — the materials table (table 26, group 0, file 0) before RS2 582:
 *
 *   count u16, then column by column over the materials whose `exists` byte
 *   was 1: valid, alpha, small, disabled, brightness, blanch, shader_id,
 *   shader_param, average_hsl u16; then, only when bytes remain, the extended
 *   block: anim_u, anim_v, an unread column, flip_v, mipmap, repeat_s,
 *   repeat_t, float_texture.
 */

static struct RSCache_Dat2MaterialTable*
material_v1_new_decode(
    const uint8_t* data,
    int data_size)
{
    struct RSCache_Buffer buffer;
    struct RSCache_Dat2MaterialTable* table = material_head_get(data, data_size, &buffer);
    if( !table )
        return NULL;

    /* 727 ImageIndexLoader names the inverse `isGroundMesh` (`byte == 0`). */
    MATERIAL_COLUMN(table, &buffer, m->valid = (g1(&buffer) == 1))
    MATERIAL_COLUMN(table, &buffer, m->alpha = (g1(&buffer) == 1))
    MATERIAL_COLUMN(table, &buffer, m->small = (g1(&buffer) == 1))
    MATERIAL_COLUMN(table, &buffer, m->disabled = (g1(&buffer) == 1))
    MATERIAL_COLUMN(table, &buffer, m->brightness = (int8_t)g1s(&buffer))
    MATERIAL_COLUMN(table, &buffer, m->blanch = (int8_t)g1s(&buffer))
    MATERIAL_COLUMN(table, &buffer, m->shader_id = (int8_t)g1s(&buffer))
    MATERIAL_COLUMN(table, &buffer, m->shader_param = (int8_t)g1s(&buffer))
    MATERIAL_COLUMN(table, &buffer, m->average_hsl = g2_12(&buffer))

    /* The extended block has no count or flag: it is there when bytes remain. */
    if( buffer.position < buffer.size )
    {
        table->has_extended = true;

        MATERIAL_COLUMN(table, &buffer, m->anim_u = (int8_t)g1s(&buffer))
        MATERIAL_COLUMN(table, &buffer, m->anim_v = (int8_t)g1s(&buffer))
        /* A column the reference reads and discards. */
        MATERIAL_COLUMN(table, &buffer, (void)g1s(&buffer))
        MATERIAL_COLUMN(table, &buffer, m->flip_v = (g1(&buffer) == 1))
        MATERIAL_COLUMN(table, &buffer, m->mipmap = (int8_t)g1s(&buffer))
        MATERIAL_COLUMN(table, &buffer, m->repeat_s = (g1(&buffer) == 1))
        MATERIAL_COLUMN(table, &buffer, m->repeat_t = (g1(&buffer) == 1))
        MATERIAL_COLUMN(table, &buffer, m->float_texture = (g1(&buffer) == 1))
    }

    table->_consumed = (int32_t)buffer.position;
    return material_refuse_short(table, &buffer);
}

const struct RSCache_MaterialForm RSCACHE_MATERIAL_V1 = {
    .name = "material_v1",
    .new_decode = material_v1_new_decode,
};
