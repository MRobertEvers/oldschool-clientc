/*
 * torirspack client-ids: the body decoding it judges client records by
 * (torirspack_clientids.h). A param key is read out of a client obj body,
 * the highest key a 24-bit field holds, and
 * a record that carries no params has none.
 */
#include "torirspack_clientids.h"

#include <rscache.h>

#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failed;

#define CHECK(cond)                                                                    \
    do                                                                                 \
    {                                                                                  \
        g_checks++;                                                                    \
        if( !(cond) )                                                                  \
        {                                                                              \
            g_failed++;                                                                \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
        }                                                                              \
    } while( 0 )

int
main(void)
{
    struct RSCache profile = RSCache_ProfileForIdentity(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2,
                                                        243, RSCACHE_QUIRK_NONE);
    int32_t keys[8];
    int32_t values[8];
    uint8_t kinds[8];
    /* An obj with two params, both in osrs243's 3-byte key: a small one and
     * the largest the field holds. */
    static const uint8_t obj_two[] = {
        249, 2,
        RSCACHE_PARAM_INT, 0x00, 0x00, 0x10, 0, 0, 0, 7,
        RSCACHE_PARAM_INT, 0xFF, 0xFF, 0xFF, 0, 0, 0, 9,
        0,
    };
    /* An obj with no params. */
    static const uint8_t obj_none[] = { 0 };
    int count;

    CHECK(profile.rev != 0);
    count = TorirsPack_BodyParams(&profile, RSCACHE_DAT2_CONFIG_KIND_OBJECT, obj_two,
                                  (int)sizeof(obj_two), keys, values, kinds, 8);
    CHECK(count == 2);
    CHECK(count == 2 && keys[0] == 0x10 && values[0] == 7 && kinds[0] == RSCACHE_PARAM_INT);
    CHECK(count == 2 && keys[1] == 0x00FFFFFF && values[1] == 9);
    count = TorirsPack_BodyParams(&profile, RSCACHE_DAT2_CONFIG_KIND_OBJECT, obj_none,
                                  (int)sizeof(obj_none), keys, values, kinds, 8);
    CHECK(count == 0);
    CHECK(TorirsPack_BodyParams(&profile, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, obj_none,
                                (int)sizeof(obj_none), keys, values, kinds, 8) == -1);
    printf("torirspack client-ids: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
