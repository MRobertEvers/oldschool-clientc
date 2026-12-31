#include "pow_sha256.h"

#include "sha256.h"

#include <assert.h>
#include <string.h>

/* Java's Long.toHexString: lowercase, no leading zeros, "0" for zero. */
static int
hex_lower(uint64_t v, char* out)
{
    static char const digits[] = "0123456789abcdef";
    char tmp[17];
    int n = 0;
    if( v == 0 )
    {
        out[0] = '0';
        return 1;
    }
    while( v )
    {
        tmp[n++] = digits[v & 0xf];
        v >>= 4;
    }
    for( int i = 0; i < n; i++ )
        out[i] = tmp[n - 1 - i];
    return n;
}

void
pow_sha256_search_begin(
    struct pow_sha256_search* search,
    int version,
    int difficulty,
    char const* salt,
    size_t salt_len)
{
    char hex[2 * 16];
    int len;

    assert(search);
    assert(salt);
    len = hex_lower((uint32_t)version, hex);
    len += hex_lower((uint32_t)difficulty, hex + len);
    sha256_init(&search->begun);
    sha256_update(&search->begun, (uint8_t const*)hex, (size_t)len);
    sha256_update(&search->begun, (uint8_t const*)salt, salt_len);
    search->difficulty = difficulty;
    search->next = 0;
}

int
pow_sha256_search_try(
    struct pow_sha256_search* search,
    uint64_t count,
    uint64_t* out_result)
{
    uint8_t digest[SHA256_DIGEST_BYTES];
    char hex[16];

    assert(search);
    for( ; count > 0; count-- )
    {
        uint64_t const candidate = search->next++;
        struct sha256_ctx hash = search->begun;
        int const len = hex_lower(candidate, hex);

        sha256_update(&hash, (uint8_t const*)hex, (size_t)len);
        sha256_final(&hash, digest);
        if( sha256_leading_zero_bits(digest) >= search->difficulty )
        {
            if( out_result )
                *out_result = candidate;
            return 1;
        }
    }
    return 0;
}

int
pow_sha256_solve(
    int version,
    int difficulty,
    char const* salt,
    uint64_t max_attempts,
    uint64_t* out_result)
{
    struct pow_sha256_search search;

    pow_sha256_search_begin(&search, version, difficulty, salt, strlen(salt));
    return pow_sha256_search_try(&search, max_attempts ? max_attempts : UINT64_MAX, out_result);
}

int
pow_sha256_verify(
    int version,
    int difficulty,
    char const* salt,
    uint64_t result)
{
    struct pow_sha256_search search;

    pow_sha256_search_begin(&search, version, difficulty, salt, strlen(salt));
    search.next = result;
    return pow_sha256_search_try(&search, 1, NULL);
}
