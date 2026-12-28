#include "trspk_host.h"

#include <stdio.h>
#include <stdlib.h>

/* STAND-INS: the declarations are agreed, what is behind them comes with the
 * zones cut into parts. Nobody calls them before. */
static void
not_yet(char const* what)
{
    fprintf(stderr, "trspk: %s is not there yet\n", what);
    abort();
}

bool
trspk_host_streams(void)
{
    return false;
}

uint32_t
trspk_host_losses(void)
{
    return 0u;
}

void
trspk_host_player(
    int zone_x,
    int zone_z)
{
    (void)zone_x;
    (void)zone_z;
}

int
trspk_host_zone_parts(
    int zone_x,
    int zone_z,
    uint32_t tag,
    struct TRSPK_ZonePart const** out_parts)
{
    (void)zone_x;
    (void)zone_z;
    (void)tag;
    (void)out_parts;
    not_yet("trspk_host_zone_parts");
    return -1;
}

bool
trspk_host_zone_held(
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    (void)zone_x;
    (void)zone_z;
    (void)tag;
    return false;
}

bool
trspk_host_zone_claim(
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    (void)zone_x;
    (void)zone_z;
    (void)tag;
    return false;
}

void
trspk_host_zone_bake(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part,
    uint32_t from,
    uint32_t amount)
{
    (void)zone_x;
    (void)zone_z;
    (void)tag;
    (void)part;
    (void)from;
    (void)amount;
    not_yet("trspk_host_zone_bake");
}

bool
trspk_host_zone_buffer(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part)
{
    (void)zone_x;
    (void)zone_z;
    (void)tag;
    (void)part;
    not_yet("trspk_host_zone_buffer");
    return false;
}

bool
trspk_host_zone_send(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part)
{
    (void)zone_x;
    (void)zone_z;
    (void)tag;
    (void)part;
    not_yet("trspk_host_zone_send");
    return false;
}
