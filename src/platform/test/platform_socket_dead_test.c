/*
 * A game socket whose send fails is a closed connection, not a quiet one.
 *
 * An iPhone that locks its screen has its WebSocket killed. On unlock the
 * client's next packet failed "Socket not connected"; sockstream marked the
 * stream ERROR, every read after it returned INVALID_STREAM, and the
 * transport read that as would-block -- so the client stayed "in the game" on
 * a dead socket and sent a logout nobody could answer (2026-12-09).
 *
 * Here with a real socket: a local listener accepts the connection and resets
 * it (SO_LINGER 0), the client sends, and the transport must report the
 * connection DISCONNECTED.
 *
 * And what the frame loop's wait asks between polls (PlatformSocket_RecvWaits).
 *
 *   make -C src test-platform-socket-dead
 */
#include "cmd/cmdbus.h"
#include "net/net.h"
#include "platform/platform_socket.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int g_failures;

#define CHECK(cond, msg)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);                                   \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static void
nap_ms(int ms)
{
    struct timespec ts = { 0, ms * 1000000L };
    nanosleep(&ts, NULL);
}

/* The last connection status the transport pushed onto the bus, or -1. */
static int
last_status(struct ToriRS_CmdBus* bus, int last)
{
    struct ToriRS_CmdHeader header;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    while( CmdBus_Pop(bus, &header, payload) )
    {
        if( header.type == TORIRS_CMD_NET_STATUS )
        {
            struct ToriRS_CmdNetStatus status;
            memcpy(&status, payload, sizeof(status));
            last = status.status;
        }
    }
    return last;
}

int
main(void)
{
    static struct ToriRS_Network net;
    static struct ToriRS_CmdBus bus;
    struct sockaddr_in addr;
    socklen_t addr_len = sizeof(addr);
    struct linger hard = { 1, 0 };
    struct PlatformSocket* sock;
    char spec[64];
    int listener;
    int peer = -1;
    int status = -1;
    int i;

    signal(SIGPIPE, SIG_IGN); /* as the client does */
    CmdRing_Init(&net.out);
    CmdBus_Init(&bus);

    listener = socket(AF_INET, SOCK_STREAM, 0);
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(listener, (struct sockaddr*)&addr, sizeof(addr)) == 0, "bind");
    CHECK(listen(listener, 1) == 0, "listen");
    CHECK(getsockname(listener, (struct sockaddr*)&addr, &addr_len) == 0, "getsockname");
    snprintf(spec, sizeof(spec), "127.0.0.1:%d", ntohs(addr.sin_port));

    sock = PlatformSocket_New(43594);
    CmdRing_Push(&net.out, TORIRS_NET_OUT_CONNECT, (uint8_t const*)spec, (uint16_t)strlen(spec));
    for( i = 0; i < 200 && status != TORIRS_NET_STATUS_CONNECTED; i++ )
    {
        PlatformSocket_Poll(sock, &net, &bus);
        status = last_status(&bus, status);
        nap_ms(5);
    }
    CHECK(status == TORIRS_NET_STATUS_CONNECTED, "the client did not connect");
    peer = accept(listener, NULL, NULL);
    CHECK(peer >= 0, "accept");

    /* What a wait looks for: something to receive, and it takes nothing. */
    CHECK(!PlatformSocket_RecvWaits(sock), "nothing was sent, and something waits");
    CHECK(send(peer, "ab", 2, 0) == 2, "send");
    for( i = 0; i < 100 && !PlatformSocket_RecvWaits(sock); i++ )
        nap_ms(1);
    CHECK(PlatformSocket_RecvWaits(sock), "two bytes came, and nothing waits");
    CHECK(PlatformSocket_RecvWaits(sock), "looking took them");
    PlatformSocket_Poll(sock, &net, &bus);
    {
        struct ToriRS_CmdHeader header;
        static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
        CHECK(CmdBus_Pop(&bus, &header, payload) && header.type == TORIRS_CMD_NET_RECV && header.length == 2,
            "the poll did not receive both");
    }
    CHECK(!PlatformSocket_RecvWaits(sock), "received, and something waits");

    /* The far end goes away with a reset, as a killed WebSocket does. */
    setsockopt(peer, SOL_SOCKET, SO_LINGER, &hard, sizeof(hard));
    close(peer);
    nap_ms(50);

    /* The client's next packets: the send fails, and the poll must close. */
    for( i = 0; i < 20 && status != TORIRS_NET_STATUS_DISCONNECTED; i++ )
    {
        static uint8_t const keepalive[1] = { 0 };
        CmdRing_Push(&net.out, TORIRS_NET_OUT_SEND_DATA, keepalive, sizeof(keepalive));
        PlatformSocket_Poll(sock, &net, &bus);
        status = last_status(&bus, status);
        nap_ms(10);
    }
    CHECK(status == TORIRS_NET_STATUS_DISCONNECTED, "a socket whose send failed still reads as connected");

    PlatformSocket_Free(sock);
    close(listener);
    if( g_failures )
    {
        printf("platform_socket_dead_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("platform_socket_dead_test: OK\n");
    return 0;
}
