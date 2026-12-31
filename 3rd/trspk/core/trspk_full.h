#ifndef TRSPK_FULL_H
#define TRSPK_FULL_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * A table whose need follows the world, asked for more than it has. The program ends here
 * in every build: a build without asserts would write past it, and crash or draw wrongly
 * some time later, somewhere else.
 */
static inline void
trspk_check_room(
    char const* what,
    uint32_t asked,
    uint32_t most)
{
    if( asked <= most )
        return;
    fprintf(stderr, "trspk: %s: %u asked, %u at most\n", what, (unsigned)asked, (unsigned)most);
    abort();
}

#endif
