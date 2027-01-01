#ifndef SRC_NET_SYSTEM_RANDOM_H
#define SRC_NET_SYSTEM_RANDOM_H

#include <stddef.h>

/**
 * `size` bytes of the operating system's own random numbers: the one source
 * for whatever is a secret, as a login's cipher seed is.
 *
 * Aborts, in every build, where the system gives none.
 */
void
SystemRandom_FillBytes(
    void* out,
    size_t size);

#endif
