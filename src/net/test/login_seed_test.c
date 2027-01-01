/*
 * One login on each generation's wire, as a client makes it: prints what its
 * cipher does with the seed, never the seed. login_seed_test.py runs this
 * twice and compares.
 */
#include "cmd/cmdbus.h"
#include "net/isaac.h"
#include "net/net.h"
#include "net/rev/gameproto_revisions.h"
#include "net/torirs_control.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* TEST_RSA_E = "10001";
static const char* TEST_RSA_N = "b6f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f1";

static void
stated_seed(
    void* user,
    int32_t* seed)
{
    (void)user;
    for( int i = 0; i < 4; i++ )
        seed[i] = 1000 + i;
}

/* Log in on `revision` until the login block is out: its serverVersion field,
 * or -1 for a wire that has none. */
static long
log_in(
    char const* revision,
    int stated)
{
    static uint8_t payload[65536];
    static struct ToriRS_Network net;
    struct ToriRS_CmdHeader header;
    uint8_t status = TORIRS_NET_STATUS_CONNECTED;
    uint8_t reply[17] = { 0 };
    /* The OSRS wires take the 9-byte answer, revision 1 its status alone, and
     * LostCity's the status and the server's half of the seed. */
    int const reply_size = strncmp(revision, "rs", 2) == 0  ? 17
                           : strcmp(revision, "osrs1") == 0 ? 1
                                                            : 9;
    long server_version = -1;

    ToriRS_Network_Init(&net, GameProtoRev_ByName(revision), TEST_RSA_E, TEST_RSA_N);
    if( strcmp(revision, "osrs243") == 0 )
        ToriRS_Network_SetPackRevconfig(&net, "pack_revconfig_test");
    if( stated )
        ToriRS_Network_SetSeedFn(&net, stated_seed, NULL);
    ToriRS_Network_ConnectLogin(&net, "seed:0", "seeduser", "seedpass");
    ToriRS_Network_HandleCmd(&net, TORIRS_CMD_NET_STATUS, &status, 1);
    for( int round = 0; round < 8; round++ )
    {
        int blocks = 0;

        while( ToriRS_Network_PopOut(&net, &header, payload) )
        {
            if( header.type != TORIRS_NET_OUT_SEND_DATA )
                continue;
            if( header.length > 20 && payload[0] == 16 )
            {
                blocks++;
                server_version = ((long)payload[11] << 24) | ((long)payload[12] << 16) |
                                 ((long)payload[13] << 8) | (long)payload[14];
            }
        }
        if( blocks )
            break;
        if( round == 0 )
            ToriRS_Network_HandleCmd(&net, TORIRS_CMD_NET_RECV, reply, reply_size);
    }
    printf("%s %s", revision, stated ? "stated" : "system");
    for( int i = 0; i < 4; i++ )
        printf(" %08x", (unsigned)isaac_next(net.random_out));
    printf("\n");
    return server_version;
}

int
main(void)
{
    int failures = 0;

    if( log_in("osrs243", 0) != TORIRS_CONTROL_LOGIN_SYSTEM_SEED )
    {
        printf("FAIL: the block does not say that its seed is the system's\n");
        failures++;
    }
    if( log_in("osrs243", 1) != 0 )
    {
        printf("FAIL: the block says so of a seed it was handed\n");
        failures++;
    }
    (void)log_in("osrs1", 0);
    (void)log_in("rs254", 0);
    (void)log_in("rs225", 0);
    return failures != 0;
}
