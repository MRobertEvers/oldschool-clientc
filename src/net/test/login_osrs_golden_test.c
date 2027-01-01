/*
 * The OSRS login block of a stock (unmarked) client, byte for byte.
 *
 * The ToriRS agreement (login_osrs_block.h) rides only in a block whose
 * subVersion is ours. A block without it must be exactly what this tree's
 * client sent before the agreement existed: the golden below is cf1cb42b's
 * block for the same seeds, name and CRCs, with its subVersion ("TORI", the
 * only marking that tree had) written as a stock client's
 * (OSRS_LOGIN_STOCK_SUBVERSION). Any other byte that moves is a stock world
 * reading a block it cannot parse.
 *
 * Built with -DGOLDEN_CAPTURE it prints the block instead (how the golden was
 * taken at cf1cb42b, which has no stock mode and no pack name to state).
 */
#include "net/login/login_osrs_block.h"
#include "net/net.h"
#include "net/rev/gameproto_revisions.h"
#include "net/torirs_control.h"
#include "cmd/cmdbus.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* TEST_RSA_E = "10001";
static const char* TEST_RSA_N =
    "b6f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f1";

/* cf1cb42b's GAMELOGIN for the run below, subVersion bytes (7..10) set to
 * the stock value. */
static const char* GOLDEN =
#include "login_osrs_golden.inc"
    ;

static void
seed_fn(
    void* user,
    int32_t* seed)
{
    (void)user;
    seed[0] = 0x13571357;
    seed[1] = 0x24682468;
    /* The other two words of the block's capture. */
    seed[2] = 1045618677;
    seed[3] = 1863967299;
}

/* Run the handshake to the login block; returns its length in `out`. */
static int
login_block(
    int stock,
    uint8_t* out,
    int cap)
{
    static struct ToriRS_Network net;
    struct ToriRS_CmdHeader header;
    static uint8_t payload[65536];
    uint32_t crc[TORIRS_NET_ARCHIVE_CRC_MAX];
    int got = 0;

    memset(&net, 0, sizeof(net));
    for( int i = 0; i < TORIRS_NET_ARCHIVE_CRC_MAX; i++ )
        crc[i] = 0x01020304u * (uint32_t)(i + 1);
    ToriRS_Network_Init(&net, GameProtoRev_ByName("osrs243"), TEST_RSA_E, TEST_RSA_N);
    ToriRS_Network_SetSeedFn(&net, seed_fn, NULL);
#ifndef GOLDEN_CAPTURE
    ToriRS_Network_SetPackRevconfig(&net, "pack_revconfig_osrs243");
    if( stock )
        ToriRS_Network_SetLoginStock(&net);
#else
    (void)stock;
#endif
    ToriRS_Network_SetArchiveCrcs(&net, crc, 23);
    ToriRS_Network_ConnectLogin(&net, "golden:0", "goldenuser", "goldenpass");
    ToriRS_Network_HandleCmd(&net, TORIRS_CMD_NET_STATUS, NULL, 0);
    {
        uint8_t status = TORIRS_NET_STATUS_CONNECTED;
        ToriRS_Network_HandleCmd(&net, TORIRS_CMD_NET_STATUS, &status, 1);
    }
    for( int round = 0; round < 16 && !got; round++ )
    {
        while( ToriRS_Network_PopOut(&net, &header, payload) )
        {
            if( header.type != TORIRS_NET_OUT_SEND_DATA )
                continue;
            if( payload[0] == 14 && header.length <= 2 )
            {
                /* INIT_GAME_CONNECTION: status 0 and a fixed session id. */
                uint8_t reply[9] = { 0, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef };
                ToriRS_Network_HandleCmd(&net, TORIRS_CMD_NET_RECV, reply, 9);
                continue;
            }
            if( (int)header.length > cap )
            {
                fprintf(stderr, "login-osrs-golden: a %u-byte block\n", header.length);
                exit(1);
            }
            memcpy(out, payload, header.length);
            got = (int)header.length;
        }
    }
    return got;
}

int
main(void)
{
    static uint8_t block[8192];
    static uint8_t marked[8192];
    int len = login_block(1, block, (int)sizeof(block));
    int marked_len;
    char hex[2 * 8192 + 1];

    if( len <= 0 )
    {
        fprintf(stderr, "login-osrs-golden: FAIL: no login block\n");
        return 1;
    }
    for( int i = 0; i < len; i++ )
        snprintf(hex + 2 * i, 3, "%02x", block[i]);
#ifdef GOLDEN_CAPTURE
    printf("%s\n", hex);
    return 0;
#else
    marked_len = login_block(0, marked, (int)sizeof(marked));
    if( strcmp(hex, GOLDEN) != 0 )
    {
        fprintf(stderr, "login-osrs-golden: FAIL: the stock block moved\n  got  %s\n  want %s\n",
                hex, GOLDEN);
        return 1;
    }
    /* The marked block is the stock one plus the two names after the
     * username, and our subVersion. */
    if( marked_len != len + (int)strlen("osrs243") + 1 + (int)strlen("pack_revconfig_osrs243") + 1 )
    {
        fprintf(stderr, "login-osrs-golden: FAIL: the marked block is %d bytes, stock %d\n",
                marked_len, len);
        return 1;
    }
    if( marked[7] != 'T' || marked[8] != 'O' || marked[9] != 'R' || marked[10] != 'I' )
    {
        fprintf(stderr, "login-osrs-golden: FAIL: the marked block's subVersion is not ours\n");
        return 1;
    }
    printf("login-osrs-golden: stock block unchanged from cf1cb42b (%d bytes); marked block "
           "carries the agreement (+%d)\n",
           len, marked_len - len);
    return 0;
#endif
}
