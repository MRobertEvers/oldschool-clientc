/*
 * Handlers shared by the identkit forms (idk_forms.h). Row order is encode
 * order: 3, 1, 40, 41, the ten if-model slots, the model list -- the order
 * every identkit in the corpus writes (where 41 falls is not attested; it
 * is written beside 40).
 */

#include "idk_forms.h"

#include "../../rscache_alloc.h"
#include "../../rscache_presence.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

static void
idk_set_defaults(struct RSCache_Dat2ConfigIdk* idk)
{
    assert(idk);
    memset(idk, 0, sizeof(struct RSCache_Dat2ConfigIdk));
    idk->body_part_id = -1;
    for( int i = 0; i < 10; i++ )
        idk->if_model_ids[i] = -1;
}

static void
idk_osrs_init(void* record)
{
    idk_set_defaults((struct RSCache_Dat2ConfigIdk*)record);
}

static void
idk_finish_consumed(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    (void)state;
    ((struct RSCache_Dat2ConfigIdk*)record)->_consumed = (int)buffer->position;
}

static bool
idk_fits_u16(int value)
{
    return value >= 0 && value <= 0xFFFF;
}

/* 1 */
static bool
idk_body_part_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    ((struct RSCache_Dat2ConfigIdk*)record)->body_part_id = g1(buffer);
    return true;
}

static void
idk_body_part_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigIdk* idk = record;
    assert(idk->body_part_id >= 0);
    assert(idk->body_part_id <= 255);
    p1(buffer, row->code);
    p1(buffer, idk->body_part_id);
}

/* 3 */
static bool
idk_not_selectable_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    ((struct RSCache_Dat2ConfigIdk*)record)->is_not_selectable = true;
    return true;
}

static void
idk_flag_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)record;
    p1(buffer, row->code);
}

/* 2 (u16) / 5 (i32): the same list. A repeat replaces it. */
static bool
idk_models_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigIdk* idk = record;
    bool wide = state->code == 5;
    RSCACHE_FREE(idk->model_ids);
    idk->model_ids_count = g1(buffer);
    idk->model_ids = RSCACHE_MALLOC((size_t)(idk->model_ids_count + 1) * sizeof(int));
    assert(idk->model_ids);
    for( int i = 0; i < idk->model_ids_count; i++ )
        idk->model_ids[i] = wide ? g4_1234(buffer) : g2_12(buffer);
    return true;
}

static bool
idk_models_all_fit_u16(const struct RSCache_Dat2ConfigIdk* idk)
{
    for( int i = 0; i < idk->model_ids_count; i++ )
    {
        if( !idk_fits_u16(idk->model_ids[i]) )
            return false;
    }
    return true;
}

static void
idk_models_write(
    const struct RSCache_Dat2ConfigIdk* idk,
    struct RSCache_Buffer* buffer,
    bool wide)
{
    /* A count outside u8 is refused by the fits probe (D3), not asserted. */
    p1(buffer, wide ? 5 : 2);
    p1(buffer, idk->model_ids_count);
    for( int i = 0; i < idk->model_ids_count; i++ )
    {
        if( wide )
            p4_1234(buffer, idk->model_ids[i]);
        else
            p2_12(buffer, idk->model_ids[i]);
    }
}

/* v1, row 2: the list as u16 when every id fits. */
static void
idk_models_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    if( idk_models_all_fit_u16(record) )
        idk_models_write(record, buffer, false);
}

/* v1, row 5: the list as i32 when some id does not fit a u16. */
static void
idk_models_wide_if_needed_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    if( !idk_models_all_fit_u16(record) )
        idk_models_write(record, buffer, true);
}

/* v2, row 5: always i32. */
static void
idk_models_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    idk_models_write(record, buffer, true);
}

/* 40 / 41: count, then (from, to) u16 pairs. A repeat replaces the lists. */
static bool
idk_pairs_get(
    int** from,
    int** to,
    int* count,
    struct RSCache_Buffer* buffer)
{
    RSCACHE_FREE(*from);
    RSCACHE_FREE(*to);
    *count = g1(buffer);
    *from = RSCACHE_MALLOC((size_t)(*count + 1) * sizeof(int));
    assert(*from);
    *to = RSCACHE_MALLOC((size_t)(*count + 1) * sizeof(int));
    assert(*to);
    for( int i = 0; i < *count; i++ )
    {
        (*from)[i] = g2_12(buffer);
        (*to)[i] = g2_12(buffer);
    }
    return true;
}

static void
idk_pairs_put(
    int code,
    const int* from,
    const int* to,
    int count,
    struct RSCache_Buffer* buffer)
{
    /* A count outside u8 is refused by the fits probe (D3), not asserted. */
    p1(buffer, code);
    p1(buffer, count);
    for( int i = 0; i < count; i++ )
    {
        p2_12(buffer, from[i]);
        p2_12(buffer, to[i]);
    }
}

static bool
idk_recolours_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigIdk* idk = record;
    (void)state;
    return idk_pairs_get(&idk->recolors_from, &idk->recolors_to, &idk->recolor_count, buffer);
}

static void
idk_recolours_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigIdk* idk = record;
    idk_pairs_put(row->code, idk->recolors_from, idk->recolors_to, idk->recolor_count, buffer);
}

static bool
idk_retextures_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigIdk* idk = record;
    (void)state;
    return idk_pairs_get(
        &idk->retextures_from, &idk->retextures_to, &idk->retexture_count, buffer);
}

static void
idk_retextures_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigIdk* idk = record;
    idk_pairs_put(
        row->code, idk->retextures_from, idk->retextures_to, idk->retexture_count, buffer);
}

/* 60+i (u16) / 70+i (i32): if-model slot i. */
static bool
idk_if_model_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    ((struct RSCache_Dat2ConfigIdk*)record)->if_model_ids[state->code - 60] = g2_12(buffer);
    return true;
}

static bool
idk_if_model_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    ((struct RSCache_Dat2ConfigIdk*)record)->if_model_ids[state->code - 70] = g4_1234(buffer);
    return true;
}

/* v1, row 60+i: slot i as u16 when it fits. */
static void
idk_if_model_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    int value = ((const struct RSCache_Dat2ConfigIdk*)record)->if_model_ids[row->code - 60];
    if( !idk_fits_u16(value) )
        return;
    p1(buffer, row->code);
    p2_12(buffer, value);
}

/* v1, row 70+i: slot i as i32 when it does not fit a u16. */
static void
idk_if_model_wide_if_needed_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    int value = ((const struct RSCache_Dat2ConfigIdk*)record)->if_model_ids[row->code - 70];
    if( idk_fits_u16(value) )
        return;
    p1(buffer, row->code);
    p4_1234(buffer, value);
}

/* v2, row 70+i: always i32. */
static void
idk_if_model_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p4_1234(buffer, ((const struct RSCache_Dat2ConfigIdk*)record)->if_model_ids[row->code - 70]);
}
