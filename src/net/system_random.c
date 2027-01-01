#include "net/system_random.h"

#include "log/torirs_log.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>

#if defined(__EMSCRIPTEN__)
#include <unistd.h>

/* getentropy() is Emscripten's crypto.getRandomValues, in a page, a worker and
 * node alike. It takes at most 256 bytes at once. */
static int
fill_from_system(
    uint8_t* out,
    size_t size)
{
    while( size > 0 )
    {
        size_t const step = size < 256 ? size : 256;

        if( getentropy(out, step) != 0 )
            return 0;
        out += step;
        size -= step;
    }
    return 1;
}

#elif defined(_WIN32)
#include <windows.h>
/* After windows.h, whose types it uses. */
#include <wincrypt.h>

/* CryptGenRandom, which Windows XP has as well. */
static int
fill_from_system(
    uint8_t* out,
    size_t size)
{
    HCRYPTPROV provider = 0;
    int filled;

    if( !CryptAcquireContextA(
            &provider, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT | CRYPT_SILENT) )
        return 0;
    filled = CryptGenRandom(provider, (DWORD)size, out) != 0;
    CryptReleaseContext(provider, 0);
    return filled;
}

#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)

static int
fill_from_system(
    uint8_t* out,
    size_t size)
{
    arc4random_buf(out, size);
    return 1;
}

#else
#include <stdio.h>

static int
fill_from_system(
    uint8_t* out,
    size_t size)
{
    FILE* const file = fopen("/dev/urandom", "rb");
    size_t got;

    if( !file )
        return 0;
    got = fread(out, 1, size, file);
    fclose(file);
    return got == size;
}

#endif

void
SystemRandom_FillBytes(
    void* out,
    size_t size)
{
    assert(out);
    if( !fill_from_system(out, size) )
    {
        TORIRS_ERR("torirs: this system gives no random numbers; there is no login without them\n");
        abort();
    }
}
