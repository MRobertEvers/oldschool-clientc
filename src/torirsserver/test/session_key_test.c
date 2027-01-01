/*
 * Who a GAMERECONNECT gives a character to (torirs_server_session_key.h).
 *
 * It carries no password: it shows the cipher seed of the session it wants
 * back. So the server holds it to more than that seed -- the web login the
 * session was played under, where the world is behind the sign-in gate; a seed
 * that is the system's random bytes, where only passwords are checked.
 *
 * First the rule alone, on a clock of the test's own. Then the real server
 * binary on a loopback port with its own saves, against the real client login
 * machine: over a WebSocket with the gate's cookie, as the browser and the
 * Android app come, and over plain TCP without a gate.
 *
 * Run: make -C src test-torirsserver-session-key
 */

#include "cmd/cmdbus.h"
#include "net/net.h"
#include "net/net_out.h"
#include "net/rev/gameproto_revisions.h"
#include "net/torirs_control.h"
#include "platform/net_transport_ws_frame.h"
#include "torirsserver/torirs_server.h"
#include "torirsserver/torirs_server_auth.h"
#include "torirsserver/torirs_server_claim.h"
#include "torirsserver/torirs_server_session.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TEST_PORT 43653

static int g_failures;
static char g_log_path[512];

static void
check(
    int condition,
    const char* what)
{
    printf("session-key: %-66s %s\n", what, condition ? "ok" : "FAILED");
    if( !condition )
        g_failures++;
}

/* ------------------------------------------------------------------ */
/* The rule                                                            */
/* ------------------------------------------------------------------ */

static const int32_t RIGHT[4] = { 0x11111111, -2, 3, 0x7fffffff };
static const int32_t WRONG[4] = { 0x11111111, -2, 3, 0x7ffffffe };

/* A world with "alice" in it, whose session had `web_login` at the gate. */
static struct ToriRSServer*
world_with_alice(
    struct ToriRSServerSession* session,
    int gate,
    int check_passwords,
    const char* web_login,
    int seed_is_system_random)
{
    struct ToriRSServer* world = calloc(1, sizeof(*world));
    struct ToriRSServerPlayer* alice;

    assert(world);
    memset(session, 0, sizeof(*session));
    snprintf(session->display_name, sizeof(session->display_name), "alice");
    snprintf(session->web_login, sizeof(session->web_login), "%s", web_login);
    memcpy(session->seed, RIGHT, sizeof(session->seed));
    session->seed_is_system_random = seed_is_system_random;
    world->gate = gate;
    world->check_passwords = check_passwords;
    world->player_count = 3;
    alice = &world->players[2];
    alice->active = 1;
    alice->pid = 2;
    alice->session = session;
    snprintf(alice->account_name, sizeof(alice->account_name), "alice");
    snprintf(alice->display_name, sizeof(alice->display_name), "Alice");
    ToriRSServer_ClaimKeepKey(alice, session);
    return world;
}

static int
try_seed(
    struct ToriRSServerClaims* claims,
    struct ToriRSServer* world,
    const char* web_login,
    const int32_t seed[4],
    long now_ms)
{
    struct ToriRSServerSession session;

    memset(&session, 0, sizeof(session));
    session.reconnect = 1;
    snprintf(session.display_name, sizeof(session.display_name), "alice");
    snprintf(session.web_login, sizeof(session.web_login), "%s", web_login);
    memcpy(session.presented_seed, seed, sizeof(session.presented_seed));
    return ToriRSServer_ClaimAllowed(claims, world, &session, "alice", now_ms);
}

static void
check_rule(void)
{
    static struct ToriRSServerClaims claims;
    struct ToriRSServerSession session;
    struct ToriRSServerSession back;
    struct ToriRSServerPlayer* evict;
    struct ToriRSServerPlayer* attach;
    struct ToriRSServer* world;
    int all;

    /* Behind the gate, a seed that is not said to be the system's. */
    world = world_with_alice(&session, 1, 1, "one", 0);
    check(try_seed(&claims, world, "one", RIGHT, 0), "gate: her own web login has her back");
    check(!try_seed(&claims, world, "two", RIGHT, 0), "gate: another web login does not");
    check(!try_seed(&claims, world, "", RIGHT, 0), "gate: nor a connection with none");
    all = 0;
    for( int i = 0; i < 100; i++ )
        all += try_seed(&claims, world, "two", WRONG, 0);
    check(
        all == 0 && try_seed(&claims, world, "one", RIGHT, 0),
        "gate: another web login's tries do not keep her out");
    for( int i = 0; i < TORIRSSERVER_SESSION_KEY_WRONG_MAX; i++ )
        all += try_seed(&claims, world, "one", WRONG, 1000);
    check(
        all == 0 && !try_seed(&claims, world, "one", RIGHT, 1000),
        "gate: after the limit of wrong seeds the right one is refused");
    check(
        !try_seed(
            &claims, world, "one", RIGHT, 1000 + TORIRSSERVER_SESSION_KEY_WRONG_FORGET_MS - 1),
        "gate: for a while");
    check(
        try_seed(&claims, world, "one", RIGHT, 1000 + TORIRSSERVER_SESSION_KEY_WRONG_FORGET_MS),
        "gate: and taken again");
    free(world);

    /* A key kept with no web login behind a gate opens for nobody. */
    world = world_with_alice(&session, 1, 1, "", 1);
    check(!try_seed(&claims, world, "", RIGHT, 0), "gate: a session with no web login is nobody's");
    free(world);

    /* A seed of the system's: no number of wrong tries keeps her out. */
    world = world_with_alice(&session, 1, 1, "one", 1);
    for( int i = 0; i < 1000; i++ )
        all += try_seed(&claims, world, "one", WRONG, 0);
    check(all == 0, "random seed: a thousand wrong ones are refused");
    check(try_seed(&claims, world, "one", RIGHT, 0), "random seed: and the right one still works");
    check(!try_seed(&claims, world, "two", RIGHT, 0), "random seed: from her web login only");
    free(world);

    /* Passwords, no gate. */
    world = world_with_alice(&session, 0, 1, "", 0);
    check(
        !try_seed(&claims, world, "", RIGHT, 0),
        "no gate: a seed not said to be the system's has nobody back");
    free(world);
    world = world_with_alice(&session, 0, 1, "", 1);
    check(try_seed(&claims, world, "", RIGHT, 0), "no gate: one that is said to be does");
    check(!try_seed(&claims, world, "", WRONG, 0), "no gate: and only the right one");
    free(world);

    /* A development world, as it was. */
    world = world_with_alice(&session, 0, 0, "", 0);
    for( int i = 0; i < 100; i++ )
        all += try_seed(&claims, world, "", WRONG, 0);
    check(all == 0 && try_seed(&claims, world, "", RIGHT, 0), "no passwords: the seed is all");

    /* A session that came back by a reconnect, whose client is not heard yet. */
    world->gate = 1;
    world->check_passwords = 1;
    memset(&back, 0, sizeof(back));
    back.reconnect = 1;
    snprintf(back.web_login, sizeof(back.web_login), "one");
    memcpy(back.presented_seed, RIGHT, sizeof(back.presented_seed));
    back.seed[0] = 77;
    back.seed_is_system_random = 1;
    ToriRSServer_ClaimKeepKey(&world->players[2], &back);
    check(
        try_seed(&claims, world, "one", RIGHT, 0) && try_seed(&claims, world, "one", back.seed, 0),
        "not heard yet: the key it showed and its own have her back");
    check(!try_seed(&claims, world, "two", RIGHT, 0), "not heard yet: from her web login only");
    for( int i = 0; i < 100; i++ )
        all += try_seed(&claims, world, "one", WRONG, 0);
    check(
        all == 0 && !try_seed(&claims, world, "one", RIGHT, 0) &&
            try_seed(&claims, world, "one", back.seed, 0),
        "not heard yet: wrong keys end the shown one, not her own");
    ToriRSServer_ClaimForgetShownSeed(&world->players[2]);
    check(
        !try_seed(&claims, world, "one", RIGHT, 1000000) &&
            try_seed(&claims, world, "one", back.seed, 0),
        "heard: only its own");

    /* The record of a player that left: the last session's and no other. */
    world->gate = 1;
    world->check_passwords = 1;
    snprintf(session.web_login, sizeof(session.web_login), "one");
    ToriRSServer_ClaimKeepKey(&world->players[2], &session);
    ToriRSServer_ClaimNoteDeparted(&claims, &world->players[2], 0);
    world->players[2].active = 0;
    check(
        !try_seed(&claims, world, "two", RIGHT, 0),
        "left: another web login does not have her back");
    check(try_seed(&claims, world, "one", RIGHT, 0), "left: her own does");
    check(try_seed(&claims, world, "one", RIGHT, 0), "left: asking spends nothing");
    check(
        !try_seed(&claims, world, "one", RIGHT, TORIRSSERVER_CLAIM_WINDOW_MS + 1),
        "left: not forever");
    session.seed[0] ^= 1;
    ToriRSServer_ClaimKeepKey(&world->players[2], &session);
    ToriRSServer_ClaimNoteDeparted(&claims, &world->players[2], 0);
    check(
        !try_seed(&claims, world, "one", RIGHT, 0),
        "left again: the earlier session's key is over");
    check(try_seed(&claims, world, "one", session.seed, 0), "left again: the last one's works");

    memset(&back, 0, sizeof(back));
    snprintf(back.display_name, sizeof(back.display_name), "alice");
    snprintf(back.web_login, sizeof(back.web_login), "one");
    back.reconnect = 1;
    memcpy(back.presented_seed, session.seed, sizeof(back.presented_seed));
    check(
        ToriRSServer_ClaimSlot(&claims, world, &back, 0, &evict, &attach) == 2 && !evict && !attach,
        "left again: and gives the slot she had");
    check(
        ToriRSServer_ClaimSlot(&claims, world, &back, 0, &evict, &attach) ==
            TORIRSSERVER_CLAIM_REFUSE,
        "left again: once");
    ToriRSServer_ClaimNoteDeparted(&claims, &world->players[2], 0);
    back.reconnect = 0;
    check(
        ToriRSServer_ClaimSlot(&claims, world, &back, 0, &evict, &attach) ==
                TORIRSSERVER_CLAIM_ANY_SLOT &&
            !try_seed(&claims, world, "one", session.seed, 0),
        "a login of hers ends the key of the session before it");
    free(world);
}

/* ------------------------------------------------------------------ */
/* The real server                                                     */
/* ------------------------------------------------------------------ */

static long
now_ms(void)
{
    struct timeval tv;

    gettimeofday(&tv, NULL);
    return (long)tv.tv_sec * 1000L + tv.tv_usec / 1000;
}

static int
log_count(const char* needle)
{
    char line[4096];
    int count = 0;
    FILE* file = fopen(g_log_path, "r");

    if( !file )
        return 0;
    while( fgets(line, sizeof(line), file) )
        if( strstr(line, needle) )
            count++;
    fclose(file);
    return count;
}

static int
log_wait(
    const char* needle,
    int want,
    long timeout_ms)
{
    long until = now_ms() + timeout_ms;

    while( log_count(needle) < want && now_ms() < until )
        usleep(50 * 1000);
    return log_count(needle) >= want;
}

struct Client
{
    struct ToriRS_Network net;
    int fd;
    /** Behind the gate: a WebSocket, with this web login's cookie. */
    char web_login[64];
    /** The login block says its seed is the system's random bytes. */
    int says_system_seed;
    /** Frames not yet whole. */
    uint8_t raw[262144];
    int raw_len;
    int stats;
    int logouts;
    /** What the server has sent since the login block went. */
    int block_sent;
    int bytes_after_block;
};

static int32_t g_seed_next[4];

static void
seed_from_next(
    void* user,
    int32_t* seed)
{
    (void)user;
    memcpy(seed, g_seed_next, sizeof(g_seed_next));
}

static void
client_init(
    struct Client* client,
    const char* web_login,
    int says_system_seed,
    int32_t first_word)
{
    memset(client, 0, sizeof(*client));
    client->fd = -1;
    client->says_system_seed = says_system_seed;
    snprintf(client->web_login, sizeof(client->web_login), "%s", web_login);
    ToriRS_Network_Init(
        &client->net,
        GameProtoRev_OSRS242(),
        TORIRSSERVER_RSA_PUBLIC_EXPONENT,
        TORIRSSERVER_RSA_PUBLIC_MODULUS);
    ToriRS_Network_SetPackRevconfig(&client->net, ToriRSServer_WorldPackName());
    g_seed_next[0] = first_word;
    g_seed_next[1] = first_word ^ 0x5a5a5a5a;
    g_seed_next[2] = first_word + 0x01010101;
    g_seed_next[3] = ~first_word;
    ToriRS_Network_SetSeedFn(&client->net, seed_from_next, NULL);
}

static int
dial(void)
{
    struct sockaddr_in addr;
    int nodelay = 1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(TEST_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if( fd < 0 )
        return -1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    if( connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0 )
    {
        close(fd);
        return -1;
    }
    return fd;
}

/* The upgrade, with the cookie the gate would have set for `web_login`. */
static int
open_websocket(
    int fd,
    const char* web_login)
{
    char ticket[TORIRSSERVER_GATE_TICKET_MAX];
    char text[1024];
    int len;

    ToriRSServer_GateTicketMint(web_login, (long long)time(NULL) + 600, ticket);
    len = snprintf(
        text,
        sizeof(text),
        "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\nCookie: " TORIRSSERVER_GATE_COOKIE "=%s\r\n\r\n",
        ticket);
    if( write(fd, text, (size_t)len) != len )
        return 0;
    /* Byte by byte: a frame may follow the headers at once. */
    for( len = 0; len < (int)sizeof(text) - 1 && read(fd, text + len, 1) == 1; )
    {
        text[++len] = '\0';
        if( len >= 4 && strcmp(text + len - 4, "\r\n\r\n") == 0 )
            return strncmp(text, "HTTP/1.1 101", 12) == 0;
    }
    return 0;
}

static void
client_drop(struct Client* client)
{
    int32_t status = TORIRS_NET_STATUS_DISCONNECTED;

    if( client->fd >= 0 )
        close(client->fd);
    client->fd = -1;
    client->raw_len = 0;
    ToriRS_Network_HandleCmd(
        &client->net, TORIRS_CMD_NET_STATUS, (uint8_t*)&status, sizeof(status));
}

static void
client_connected(struct Client* client)
{
    int32_t status = TORIRS_NET_STATUS_CONNECTED;

    client->fd = dial();
    client->raw_len = 0;
    client->block_sent = 0;
    client->bytes_after_block = 0;
    client->stats = 0;
    if( client->fd >= 0 && client->web_login[0] && !open_websocket(client->fd, client->web_login) )
    {
        close(client->fd);
        client->fd = -1;
    }
    if( client->fd >= 0 )
        fcntl(client->fd, F_SETFL, fcntl(client->fd, F_GETFL, 0) | O_NONBLOCK);
    ToriRS_Network_HandleCmd(
        &client->net, TORIRS_CMD_NET_STATUS, (uint8_t*)&status, sizeof(status));
}

static void
client_write(
    struct Client* client,
    uint8_t* data,
    int len)
{
    static uint8_t framed[70000];
    const uint8_t mask[4] = { 1, 2, 3, 4 };

    /* The login block: opcode, p2 length, p4 version, p4 subVersion, and the
     * p4 serverVersion (net/torirs_control.h). */
    if( client->net.state == TORIRS_NET_LOGIN && len > 20 && (data[0] == 16 || data[0] == 18) )
    {
        uint32_t said = client->says_system_seed ? TORIRS_CONTROL_LOGIN_SYSTEM_SEED : 0;

        for( int i = 0; i < 4; i++ )
            data[11 + i] = (uint8_t)(said >> (24 - 8 * i));
        client->block_sent = 1;
    }
    if( client->web_login[0] )
    {
        len = ws_frame_encode(WS_OP_BINARY, data, len, mask, framed, sizeof(framed));
        data = framed;
    }
    for( int off = 0; off < len; )
    {
        ssize_t n = write(client->fd, data + off, (size_t)(len - off));

        if( n > 0 )
            off += (int)n;
        else if( n < 0 && errno != EAGAIN && errno != EINTR )
            break;
    }
}

static void
client_deliver(
    struct Client* client,
    const uint8_t* data,
    int len)
{
    if( client->block_sent )
        client->bytes_after_block += len;
    for( int off = 0; off < len; )
    {
        int step = len - off < 60000 ? len - off : 60000;

        ToriRS_Network_HandleCmd(&client->net, TORIRS_CMD_NET_RECV, (uint8_t*)data + off, step);
        off += step;
    }
}

static void
client_read(struct Client* client)
{
    struct pollfd pfd = { client->fd, POLLIN, 0 };
    ssize_t got;

    if( poll(&pfd, 1, 20) <= 0 )
        return;
    got = read(
        client->fd, client->raw + client->raw_len, sizeof(client->raw) - (size_t)client->raw_len);
    if( got <= 0 )
    {
        if( got == 0 || (errno != EAGAIN && errno != EINTR) )
            client_drop(client);
        return;
    }
    client->raw_len += (int)got;
    if( !client->web_login[0] )
    {
        client_deliver(client, client->raw, client->raw_len);
        client->raw_len = 0;
        return;
    }
    for( ;; )
    {
        struct WsFrame frame;
        int used = 0;

        if( ws_frame_decode(client->raw, client->raw_len, &frame, &used) != WS_DECODE_OK )
            return;
        client_deliver(client, frame.payload, frame.payload_len);
        client->raw_len -= used;
        memmove(client->raw, client->raw + used, (size_t)client->raw_len);
    }
}

static void
client_pump(struct Client* client)
{
    struct ToriRS_CmdHeader header;
    static uint8_t payload[65536];
    struct RevPacket packet;

    while( ToriRS_Network_PopOut(&client->net, &header, payload) )
        if( header.type == TORIRS_NET_OUT_SEND_DATA && client->fd >= 0 )
            client_write(client, payload, (int)header.length);
    if( client->fd >= 0 )
        client_read(client);
    while( ToriRS_Network_PopPacket(&client->net, &packet) )
    {
        if( packet.packet_type == PKT_NAME_REBUILD_NORMAL ||
            packet.packet_type == PKT_NAME_REBUILD_REGION )
        {
            uint8_t buf[64];
            int len = net_out_map_build_complete(
                client->net.rev, client->net.random_out, buf, (int)sizeof(buf));

            if( len > 0 )
                ToriRS_Network_SendRaw(&client->net, buf, len);
        }
        if( packet.packet_type == PKT_NAME_UPDATE_STAT )
            client->stats++;
        if( packet.packet_type == PKT_NAME_LOGOUT ||
            packet.packet_type == PKT_NAME_LOGOUT_WITHREASON )
            client->logouts++;
    }
}

static int
client_until_game(
    struct Client* client,
    long timeout_ms)
{
    long until = now_ms() + timeout_ms;

    while( now_ms() < until )
    {
        client_pump(client);
        if( client->net.state == TORIRS_NET_GAME && client->stats >= 23 )
            return 1;
        if( client->net.state == TORIRS_NET_DISCONNECTED && client->fd < 0 )
            return 0;
    }
    return 0;
}

static void
client_settle(
    struct Client* client,
    long ms)
{
    long until = now_ms() + ms;

    while( now_ms() < until )
        client_pump(client);
}

/* A login with the password, into the game. */
static int
log_in(
    struct Client* client,
    const char* name,
    const char* password)
{
    ToriRS_Network_ConnectLogin(&client->net, "127.0.0.1", name, password);
    client_connected(client);
    if( !client_until_game(client, 60000) )
        return 0;
    client_settle(client, 700);
    return 1;
}

/* A reconnect for `name` with `seed`, from a client that was handed them. */
static int
reconnect(
    struct Client* client,
    const char* web_login,
    int says_system_seed,
    const char* name,
    const int32_t seed[4],
    int index)
{
    static int32_t next = 0x21000000;

    client_init(client, web_login, says_system_seed, next += 0x111);
    ToriRS_Network_ArmResume(&client->net, seed, index);
    ToriRS_Network_ConnectLogin(&client->net, "127.0.0.1", name, "");
    client_connected(client);
    if( !client_until_game(client, 15000) )
    {
        client_drop(client);
        return 0;
    }
    client_settle(client, 700);
    return 1;
}

/* A page reloaded, and again `delay_ms` later: the first reconnect is let in
 * and its page is gone before it sends anything. The second presents the key
 * that its page was last told: the one before, or, where the first page still
 * read the answer (`was_told`), the one that the first login made. 1 when the
 * second has the character. */
static int
reload_twice(
    struct Client* first,
    struct Client* second,
    const char* web_login,
    const char* name,
    const int32_t seed[4],
    int index,
    int was_told,
    long delay_ms)
{
    static int32_t next = 0x31000000;
    int32_t shown[4];
    int in;

    client_init(first, web_login, 0, next += 0x111);
    ToriRS_Network_ArmResume(&first->net, seed, index);
    ToriRS_Network_ConnectLogin(&first->net, "127.0.0.1", name, "");
    client_connected(first);
    for( long until = now_ms() + 5000; !first->block_sent && now_ms() < until; )
        client_pump(first);
    memcpy(shown, seed, sizeof(shown));
    if( was_told )
    {
        for( long until = now_ms() + 15000;
             first->net.state == TORIRS_NET_LOGIN && first->fd >= 0 && now_ms() < until; )
            client_read(first);
        memcpy(shown, first->net.prev_seed, sizeof(shown));
    }
    usleep((useconds_t)delay_ms * 1000);
    in = reconnect(second, web_login, 0, name, shown, index);
    client_drop(first);
    return in;
}

static void
client_log_out(struct Client* client)
{
    long until = now_ms() + 20000;
    uint8_t buf[64];
    int len = net_out_idle_timer(client->net.rev, client->net.random_out, buf, sizeof(buf));

    client->logouts = 0;
    ToriRS_Network_SendRaw(&client->net, buf, len);
    while( now_ms() < until && !client->logouts && client->fd >= 0 )
        client_pump(client);
    client_settle(client, 1500);
    client_drop(client);
    usleep(900 * 1000);
}

static pid_t
server_start(
    const char* binary,
    const char* saves,
    const char* gate)
{
    pid_t pid;

    snprintf(g_log_path, sizeof(g_log_path), "%s/server_gate_%s.log", saves, gate);
    pid = fork();

    if( pid == 0 )
    {
        int fd = open(g_log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        char port[16];

        dup2(fd, 1);
        dup2(fd, 2);
        setenv("TORIRSSERVER_SAVES", saves, 1);
        setenv("TORIRSSERVER_WORLD", "session-key-test:43653", 1);
        setenv("TORIRSSERVER_BIND", "127.0.0.1", 1);
        setenv("TORIRSSERVER_GATE", gate, 1);
        snprintf(port, sizeof(port), "%d", TEST_PORT);
        execl(binary, binary, port, "--rev", "osrs242", (char*)NULL);
        _exit(127);
    }
    for( long until = now_ms() + 240000; now_ms() < until; usleep(200 * 1000) )
    {
        int fd = dial();

        if( fd >= 0 )
        {
            close(fd);
            return pid;
        }
        if( waitpid(pid, NULL, WNOHANG) == pid )
            return -1;
    }
    return pid;
}

static void
server_stop(pid_t server)
{
    kill(server, SIGTERM);
    waitpid(server, NULL, 0);
}

static void
check_gated_world(
    const char* binary,
    const char* saves)
{
    static struct Client own, other;
    pid_t server = server_start(binary, saves, "1");
    int32_t key[4];
    int32_t newer[4];
    int32_t wrong[4];
    int index;
    int logins;
    int let_in = 0;
    int reloads[2] = { 0, 0 };
    int32_t older[4];

    check(server > 0, "the server behind the gate is listening");
    if( server <= 0 )
        return;

    client_init(&own, "one", 0, 0x11223344);
    check(log_in(&own, "holder", "Tabhidden-7q"), "web login one plays holder");
    memcpy(key, own.net.prev_seed, sizeof(key));
    index = own.net.local_index;

    check(
        !reconnect(&other, "two", 0, "holder", key, index),
        "online: web login two is refused with the right key");
    check(other.bytes_after_block == 0, "and is told nothing");
    client_settle(&own, 300);
    check(own.fd >= 0 && own.net.state == TORIRS_NET_GAME, "and holder is not disturbed");
    check(
        !reconnect(&other, "two", 0, "nobody", key, index) && other.bytes_after_block == 0,
        "a name that nobody plays ends the same way");

    client_drop(&own);
    check(log_wait("holder lost its connection", 1, 5000), "holder's link is lost");
    check(
        !reconnect(&other, "two", 0, "holder", key, index), "lost link: web login two is refused");
    check(ToriRS_Network_Reconnect(&own.net), "the page redials");
    client_connected(&own);
    check(client_until_game(&own, 30000), "lost link: web login one has holder back");
    check(log_count("holder re-attached") == 1, "the same player, re-attached");
    client_settle(&own, 700);
    memcpy(key, own.net.prev_seed, sizeof(key));

    /* A reload: the same web login, a client that holds only the key. */
    check(reconnect(&other, "one", 0, "holder", key, index), "a reloaded page has holder back");
    client_drop(&own);
    own = other;
    memcpy(key, own.net.prev_seed, sizeof(key));

    /* The first reload's own login may still be on its way when the next asks. */
    for( int was_told = 0; was_told <= 1; was_told++ )
        for( long delay = 0; delay <= 600; delay += 60 )
        {
            static struct Client first;

            if( !reload_twice(&first, &other, "one", "holder", key, index, was_told, delay) )
                continue;
            client_drop(&own);
            own = other;
            memcpy(key, own.net.prev_seed, sizeof(key));
            reloads[was_told]++;
        }
    check(reloads[0] == 11, "reloaded twice, 0 to 600 ms apart: the key before the first");
    check(reloads[1] == 11, "reloaded twice, 0 to 600 ms apart: the first one's own key");
    memcpy(older, key, sizeof(older));
    check(reconnect(&other, "one", 0, "holder", key, index), "reloaded once more");
    client_drop(&own);
    own = other;
    memcpy(key, own.net.prev_seed, sizeof(key));
    check(
        !reconnect(&other, "one", 0, "holder", older, index),
        "and once its page plays, the key before is over");

    client_log_out(&own);
    check(
        log_wait("holder idle (the client's IDLE)", 1, 5000) && own.logouts == 1,
        "holder logs out");
    check(
        !reconnect(&other, "two", 0, "holder", key, index), "logged out: web login two is refused");
    check(
        reconnect(&own, "one", 0, "holder", key, index),
        "logged out: web login one has holder back");
    memcpy(key, own.net.prev_seed, sizeof(key));

    /* The player signs in with the password from another web login. */
    client_init(&other, "two", 0, 0x55667788);
    check(
        log_in(&other, "holder", "Tabhidden-7q"), "a password login from web login two takes over");
    memcpy(newer, other.net.prev_seed, sizeof(newer));
    client_drop(&own);
    check(
        !reconnect(&own, "one", 0, "holder", key, index), "taken over: the key before it is dead");
    check(
        !reconnect(&own, "one", 0, "holder", newer, index),
        "taken over: the new one is not web login one's");
    client_drop(&other);
    usleep(1500 * 1000);
    check(reconnect(&other, "two", 0, "holder", newer, index), "taken over: it is web login two's");
    memcpy(newer, other.net.prev_seed, sizeof(newer));

    /* Wrong keys: many from another web login, then the limit. */
    memcpy(wrong, newer, sizeof(wrong));
    wrong[3] ^= 1;
    for( int i = 0; i < 20; i++ )
        let_in += reconnect(&own, "one", 0, "holder", wrong, index);
    check(let_in == 0, "20 wrong keys from web login one are refused");
    check(reconnect(&own, "two", 0, "holder", newer, index), "and do not keep web login two out");
    memcpy(newer, own.net.prev_seed, sizeof(newer));
    memcpy(wrong, newer, sizeof(wrong));
    wrong[0] ^= 1;
    for( int i = 0; i < 8; i++ )
        let_in += reconnect(&other, "two", 0, "holder", wrong, index);
    check(let_in == 0, "8 wrong keys from its own web login are refused");
    check(
        !reconnect(&other, "two", 0, "holder", newer, index),
        "and then the right one too, for a while");
    client_settle(&own, 300);
    check(own.fd >= 0 && own.net.state == TORIRS_NET_GAME, "while who plays holder plays on");
    client_drop(&own);

    /* The same with a seed said to be the system's: no limit to run into. */
    client_init(&own, "two", 1, 0x66778899);
    check(log_in(&own, "holder", "Tabhidden-7q"), "a login that says its seed is the system's");
    memcpy(newer, own.net.prev_seed, sizeof(newer));
    memcpy(wrong, newer, sizeof(wrong));
    wrong[2] ^= 1;
    for( int i = 0; i < 20; i++ )
        let_in += reconnect(&other, "two", 1, "holder", wrong, index);
    check(let_in == 0, "system's seed: 20 wrong keys are refused");
    check(
        reconnect(&other, "two", 1, "holder", newer, index),
        "system's seed: the right one still works");
    client_drop(&other);
    client_drop(&own);

    /* A name that is not all kept is not logged in under its beginning. */
    client_init(&own, "one", 0, 0x778899aa);
    check(log_in(&own, "holderx", "Tabhidden-8q"), "web login one plays an account of its own");
    client_log_out(&own);
    logins = log_count("holder logged in");
    client_init(&own, "one", 0, 0x8899aabb);
    check(
        !log_in(&own, "holder..........................x", "Tabhidden-8q"),
        "its password does not log in under the beginning of a long name");
    check(log_count("holder logged in") == logins, "and holder is not seated");
    server_stop(server);
}

static void
check_ungated_world(
    const char* binary,
    const char* saves)
{
    static struct Client own, back;
    pid_t server = server_start(binary, saves, "0");
    int32_t key[4];
    int index;

    check(server > 0, "the server with passwords and no gate is listening");
    if( server <= 0 )
        return;
    client_init(&own, "", 0, 0x11223344);
    check(log_in(&own, "plain", "Tabhidden-7q"), "a login that does not say so");
    memcpy(key, own.net.prev_seed, sizeof(key));
    index = own.net.local_index;
    check(!reconnect(&back, "", 0, "plain", key, index), "its key alone has nobody back");
    client_drop(&own);
    log_wait("plain lost its connection", 1, 5000);
    check(ToriRS_Network_Reconnect(&own.net), "its link lost, it redials with the key");
    client_connected(&own);
    check(!client_until_game(&own, 10000), "is refused");
    check(ToriRS_Network_Reconnect(&own.net), "redials again as the link watch does");
    client_connected(&own);
    check(client_until_game(&own, 60000), "and is back with its password, nobody asked");
    client_drop(&own);

    client_init(&own, "", 1, 0x22334455);
    check(log_in(&own, "plain", "Tabhidden-7q"), "a login that says its seed is the system's");
    memcpy(key, own.net.prev_seed, sizeof(key));
    client_drop(&own);
    log_wait("plain lost its connection", 3, 5000);
    check(ToriRS_Network_Reconnect(&own.net), "its link lost, it redials");
    client_connected(&own);
    check(client_until_game(&own, 30000), "and its key has the player back");
    check(log_count("plain re-attached") == 1, "re-attached, nothing reloaded");
    client_drop(&own);
    server_stop(server);
}

int
main(
    int argc,
    char** argv)
{
    const char* binary = argc > 1 ? argv[1] : "src/build_opt/torirsserver";
    const char* scratch = argc > 2 ? argv[2] : "src/build_opt";
    static char saves[512];

    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);
    snprintf(saves, sizeof(saves), "%s/session_key_saves_%d", scratch, (int)getpid());
    mkdir(saves, 0755);
    setenv("TORIRSSERVER_SAVES", saves, 1);
    /* Written here first, so that the server reads the key these tickets are
     * signed with. */
    ToriRSServer_GateKeyLoad();

    check_rule();
    check_gated_world(binary, saves);
    check_ungated_world(binary, saves);

    if( g_failures )
    {
        printf("session-key: %d failure(s); server log in %s\n", g_failures, g_log_path);
        return 1;
    }
    printf("session-key: all checks passed\n");
    return 0;
}
