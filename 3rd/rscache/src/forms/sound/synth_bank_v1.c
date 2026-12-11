/*
 * synth_bank_v1 — dat1 `sounds.dat` (config archive 8, "sound effects"):
 * `(u16 id, record)*` terminated by id 65535. Every effect is kept by id and
 * the ids in wire order (RSCache_SoundBank.order), so an encode reproduces the
 * file byte for byte.
 */

#include "synth_parts.h"

#include "../../rscache_alloc.h"

#include <assert.h>
#include <string.h>

static struct RSCache_SoundBank*
synth_bank_v1_bank_decode(
    const struct RSCache_SynthForm* form,
    char* data,
    int data_size)
{
    struct RSCache_SoundBank* bank;
    struct RSCache_Buffer buffer;
    int capacity = 0;
    int order_capacity = 0;

    assert(form);
    if( data_size <= 0 )
        return NULL;
    assert(data);

    bank = RSCACHE_MALLOC(sizeof(*bank));
    assert(bank);
    memset(bank, 0, sizeof(*bank));

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    while( true )
    {
        struct RSCache_SoundEffect* effect;
        int id;

        /* The latch is tested per record, not once at the end: a short read
         * does not move the cursor, so an untested stream would read id 0
         * forever instead of failing. */
        id = g2_12(&buffer);
        if( RSCache_BufferShortRead(&buffer) )
            goto error; /* ran out before the 65535 terminator */
        if( id == 65535 )
            break;

        if( id >= bank->count )
        {
            int want = id + 1;
            if( want > capacity )
            {
                int grow = capacity ? capacity * 2 : 64;
                struct RSCache_SoundEffect** grown;
                if( grow < want )
                    grow = want;
                grown = RSCACHE_REALLOC(bank->effects, (size_t)grow * sizeof(*grown));
                assert(grown);
                memset(grown + capacity, 0, (size_t)(grow - capacity) * sizeof(*grown));
                bank->effects = grown;
                capacity = grow;
            }
            bank->count = want;
        }
        /* A duplicate id would leak the earlier record; the reference simply
         * overwrites, so free first and keep the last one. */
        if( bank->effects[id] )
        {
            RSCache_SoundEffectFree(bank->effects[id]);
            bank->effects[id] = NULL;
        }

        effect = RSCACHE_MALLOC(sizeof(*effect));
        assert(effect);
        memset(effect, 0, sizeof(*effect));
        effect->id = id;
        if( !synth_effect_get(form, effect, &buffer) )
        {
            RSCache_SoundEffectFree(effect);
            goto error;
        }
        effect->_consumed = 0;
        bank->effects[id] = effect;

        if( bank->order_count == order_capacity )
        {
            int grow = order_capacity ? order_capacity * 2 : 64;
            int* grown = RSCACHE_REALLOC(bank->order, (size_t)grow * sizeof(int));
            assert(grown);
            bank->order = grown;
            order_capacity = grow;
        }
        bank->order[bank->order_count++] = id;
    }

    bank->_consumed = (int)buffer.position;
    return bank;

error:
    RSCache_SoundBankFree(bank);
    return NULL;
}

/*
 * Safe `out_capacity` for the encode below (RSCache_SoundBankEncodeBound).
 *
 * The larger of every present effect once, and what the encode writes: one
 * record per `order` entry. They differ only when `order` names an id twice
 * -- a file with a duplicate id decodes to the last record listed under both
 * entries, and re-encodes it twice. Counting effects alone (the bound before
 * the forms) was short there, and the encode asserted on writing past it.
 */
static uint32_t
synth_bank_v1_bound(const struct RSCache_SoundBank* bank)
{
    uint32_t by_effect = 2u;
    uint32_t by_order = 2u;
    for( int id = 0; id < bank->count; id++ )
        if( bank->effects[id] )
            by_effect += 2u + synth_effect_bound(bank->effects[id]);
    for( int index = 0; index < bank->order_count; index++ )
    {
        int sound_id = bank->order[index];
        if( sound_id < 0 || sound_id >= bank->count || !bank->effects[sound_id] )
            continue;
        by_order += 2u + synth_effect_bound(bank->effects[sound_id]);
    }
    return by_order > by_effect ? by_order : by_effect;
}

static uint32_t
synth_bank_v1_bank_encode(
    const struct RSCache_SynthForm* form,
    const struct RSCache_SoundBank* bank,
    uint8_t* out,
    uint32_t out_capacity)
{
    struct RSCache_Buffer buffer;

    assert(form);
    assert(bank);
    assert(out);
    if( out_capacity < synth_bank_v1_bound(bank) )
        return 0;
    RSCache_BufferInit(&buffer, out, out_capacity);
    /* Wire order, not id order — see RSCache_SoundBank.order. */
    for( int index = 0; index < bank->order_count; index++ )
    {
        int sound_id = bank->order[index];
        if( sound_id < 0 || sound_id >= bank->count || !bank->effects[sound_id] )
            continue;
        p2_12(&buffer, sound_id);
        synth_effect_put(form, bank->effects[sound_id], &buffer);
    }
    p2_12(&buffer, 65535);
    return RSCache_BufferLength(&buffer);
}

const struct RSCache_SynthPack RSCACHE_SYNTH_BANK_V1 = {
    .name = "synth_bank_v1",
    .bank_decode = synth_bank_v1_bank_decode,
    .bank_encode = synth_bank_v1_bank_encode,
};
