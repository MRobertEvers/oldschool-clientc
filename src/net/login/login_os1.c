/* The osrs1 login driver: login_os1.h states the wire. */
#include "login_os1.h"

#include "login_lc.h" /* LOGINPROTO_SUCCESS / _ERROR / _AWAIT_* */
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/net.h"
#include "net/system_random.h"

#include <assert.h>
#include <rsbuffer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xteas.h>

/* The archives' CRCs as the master index states them, which the block carries
 * in archive order. Nothing in this tree's servers checks them; a boot that
 * has read the 255/255 index may state them (login_os1_set_archive_crcs). */
static int32_t g_login_os1_crc[LOGIN_OS1_ARCHIVE_COUNT];

void
login_os1_set_archive_crcs(int32_t const* crcs);

void
login_os1_set_archive_crcs(int32_t const* crcs)
{
    assert(crcs);
    memcpy(g_login_os1_crc, crcs, sizeof(g_login_os1_crc));
}

enum LoginOs1State
{
    LOGIN_OS1_SEND_INIT = 0,
    LOGIN_OS1_AWAIT_INIT,
    LOGIN_OS1_AWAIT_REPLY,
    LOGIN_OS1_AWAIT_HOP,
    LOGIN_OS1_AWAIT_TAIL,
    LOGIN_OS1_DONE,
    LOGIN_OS1_ERR,
};

/* staffmodlevel, playermod, the slot (2), members. */
#define LOGIN_OS1_TAIL_BYTES 5

struct LoginOs1
{
    struct ToriRS_Network* net;
    enum LoginOs1State state;
    char username[64];
    char password[64];
    int32_t seed[4];
    int reply_code;
    int local_index;

    uint8_t in[8];
    int in_len;

    uint8_t out[1024];
    int out_len;
    int out_off;
};

static void
login_os1_default_seed(int32_t* seed)
{
    uint32_t drawn[4];

    /* Client.loginPoll: four of (int)(Math.random() * 99999999). */
    SystemRandom_FillBytes(drawn, sizeof(drawn));
    for( int i = 0; i < 4; i++ )
        seed[i] = (int32_t)(drawn[i] % 99999999);
}

/* How many bytes the machine waits for: recv takes no more, since the byte
 * after the last one is the game stream's. */
static int
login_os1_wanted(struct LoginOs1 const* h)
{
    if( h->state == LOGIN_OS1_AWAIT_INIT || h->state == LOGIN_OS1_AWAIT_REPLY ||
        h->state == LOGIN_OS1_AWAIT_HOP )
        return 1 - h->in_len;
    if( h->state == LOGIN_OS1_AWAIT_TAIL )
        return LOGIN_OS1_TAIL_BYTES - h->in_len;
    return 0;
}

static void*
login_os1_new(
    struct ToriRS_Network* net,
    char const* username,
    char const* password)
{
    struct LoginOs1* h;

    assert(net);
    assert(username);
    assert(password);
    h = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*h));
    assert(h);
    h->net = net;
    h->state = LOGIN_OS1_SEND_INIT;
    h->reply_code = -1;
    h->local_index = -1;
    snprintf(h->username, sizeof(h->username), "%s", username);
    snprintf(h->password, sizeof(h->password), "%s", password);
    if( net->seed_fn )
    {
        /* The injected source fills two words, as the classic driver's does;
         * this wire has no server seed, so the other two are derived. */
        net->seed_fn(net->seed_user, h->seed);
        h->seed[2] = h->seed[0] ^ 0x5bd1e995;
        h->seed[3] = h->seed[1] ^ 0x1b873593;
    }
    else
        login_os1_default_seed(h->seed);
    return h;
}

/* RSA, as Packet.rsaenc writes it: p2(len) then BigInteger.toByteArray.
 * Returns the bytes written to `dst`, or 0 when the block would not encrypt. */
static int
login_os1_rsaenc(
    struct LoginOs1* h,
    uint8_t const* plain,
    int plain_len,
    uint8_t* dst,
    int cap)
{
    uint8_t enc[520];
    int8_t temp[512];
    int enclen;
    int lead;

    assert(plain_len <= (int)sizeof(temp));
    memcpy(temp, plain, (size_t)plain_len);
    enclen = rsa_crypt(&h->net->rsa, temp, plain_len, enc + 1, (int)sizeof(enc) - 1);
    if( enclen <= 0 )
        return 0;
    /* Positive in two's complement: a set top bit takes a 0 byte in front. */
    lead = (enc[1] & 0x80) ? 1 : 0;
    enc[0] = 0;
    if( 2 + lead + enclen > cap )
        return 0;
    dst[0] = (uint8_t)((enclen + lead) >> 8);
    dst[1] = (uint8_t)(enclen + lead);
    memcpy(dst + 2, enc + 1 - lead, (size_t)(enclen + lead));
    return 2 + lead + enclen;
}

static int
login_os1_build(struct LoginOs1* h)
{
    uint8_t rsabuf[256];
    uint8_t rsaout[520];
    uint8_t body[512];
    struct RSCache_Buffer rbuf;
    struct RSCache_Buffer bbuf;
    struct RSCache_Buffer obuf;
    int rsalen;
    int32_t seed_in[4];

    RSCache_BufferInit(&rbuf, rsabuf, sizeof(rsabuf));
    p1(&rbuf, LOGIN_OS1_RSA_MAGIC);
    for( int i = 0; i < 4; i++ )
        p4_1234(&rbuf, h->seed[i]);
    p8_12345678(&rbuf, (int64_t)0);
    pjstr(&rbuf, h->password);
    rsalen = login_os1_rsaenc(h, rsabuf, (int)rbuf.position, rsaout, (int)sizeof(rsaout));
    if( rsalen <= 0 )
        return 0;

    RSCache_BufferInit(&bbuf, body, sizeof(body));
    pjstr(&bbuf, h->username);
    p1(&bbuf, h->net->lowmem ? 1 : 0);
    for( int i = 0; i < LOGIN_OS1_UID_BYTES; i++ )
        p1(&bbuf, 0);
    for( int i = 0; i < LOGIN_OS1_ARCHIVE_COUNT; i++ )
        p4_1234(&bbuf, g_login_os1_crc[i]);
    /* tinyenc: whole 8-byte blocks, any tail left in the clear. */
    xteas_encrypt((char*)body, (int)bbuf.position, h->seed);

    RSCache_BufferInit(&obuf, h->out, sizeof(h->out));
    p1(&obuf, h->net->reconnect && h->net->rev->reconnect_kind == NET_RECONNECT_CREDS
                  ? LOGIN_OS1_OP_GAMERECONNECT
                  : LOGIN_OS1_OP_GAMELOGIN);
    p2_12(&obuf, 4 + rsalen + (int)bbuf.position);
    p4_1234(&obuf, h->net->rev->client_version);
    pdata(&obuf, rsaout, rsalen);
    pdata(&obuf, body, bbuf.position);
    h->out_len = (int)obuf.position;
    h->out_off = 0;

    isaac_seed(h->net->random_out, (int*)h->seed, 4);
    for( int i = 0; i < 4; i++ )
        seed_in[i] = h->seed[i] + 50;
    isaac_seed(h->net->random_in, (int*)seed_in, 4);
    memcpy(h->net->prev_seed, h->seed, sizeof(h->seed));
    h->net->has_prev_seed = 1;
    return 1;
}

static void
login_os1_stage_init(struct LoginOs1* h)
{
    h->out[0] = LOGIN_OS1_OP_INIT;
    h->out_len = 1;
    h->out_off = 0;
}

static int
login_os1_recv(
    void* handle,
    uint8_t const* data,
    int size)
{
    struct LoginOs1* h = handle;
    int take;

    assert(h);
    if( size <= 0 )
        return 0;
    assert(data);
    take = login_os1_wanted(h);
    if( take > size )
        take = size;
    if( take <= 0 )
        return 0;
    memcpy(h->in + h->in_len, data, (size_t)take);
    h->in_len += take;
    return take;
}

static int
login_os1_send(
    void* handle,
    uint8_t* out,
    int out_size)
{
    struct LoginOs1* h = handle;
    int avail;

    assert(h);
    assert(out);
    avail = h->out_len - h->out_off;
    if( avail <= 0 )
        return 0;
    if( avail > out_size )
        avail = out_size;
    memcpy(out, h->out + h->out_off, (size_t)avail);
    h->out_off += avail;
    if( h->out_off >= h->out_len )
        h->out_len = h->out_off = 0;
    return avail;
}

static int
login_os1_refuse(
    struct LoginOs1* h,
    int code)
{
    TORIRS_ERR("loginproto: osrs1 login refused, reply=%d\n", code);
    h->reply_code = code;
    h->state = LOGIN_OS1_ERR;
    return LOGINPROTO_ERROR;
}

static int
login_os1_poll(void* handle)
{
    struct LoginOs1* h = handle;
    int reply;

    assert(h);
    if( h->state == LOGIN_OS1_SEND_INIT )
    {
        login_os1_stage_init(h);
        h->state = LOGIN_OS1_AWAIT_INIT;
        return LOGINPROTO_AWAIT_SEND;
    }
    if( h->state == LOGIN_OS1_AWAIT_INIT )
    {
        if( h->in_len < 1 )
            return LOGINPROTO_AWAIT_RECV;
        reply = h->in[0];
        h->in_len = 0;
        if( reply != 0 )
            return login_os1_refuse(h, reply);
        if( !login_os1_build(h) )
        {
            TORIRS_ERR("loginproto: osrs1 login block did not encrypt\n");
            h->state = LOGIN_OS1_ERR;
            return LOGINPROTO_ERROR;
        }
        h->state = LOGIN_OS1_AWAIT_REPLY;
        return LOGINPROTO_AWAIT_SEND;
    }
    if( h->state == LOGIN_OS1_AWAIT_REPLY )
    {
        if( h->in_len < 1 )
            return LOGINPROTO_AWAIT_RECV;
        reply = h->in[0];
        h->in_len = 0;
        if( reply == LOGIN_OS1_REPLY_OK )
        {
            h->state = LOGIN_OS1_AWAIT_TAIL;
            return LOGINPROTO_AWAIT_RECV;
        }
        if( reply == LOGIN_OS1_REPLY_RECONNECTED && h->net->reconnect )
        {
            /* reconnectDone: the session goes on; no slot is restated. */
            h->state = LOGIN_OS1_DONE;
            return LOGINPROTO_SUCCESS;
        }
        if( reply == LOGIN_OS1_REPLY_HOP )
        {
            h->reply_code = reply;
            h->state = LOGIN_OS1_AWAIT_HOP;
            return LOGINPROTO_AWAIT_RECV;
        }
        return login_os1_refuse(h, reply);
    }
    if( h->state == LOGIN_OS1_AWAIT_HOP )
    {
        if( h->in_len < 1 )
            return LOGINPROTO_AWAIT_RECV;
        /* The client waits (byte + 3) seconds and tries again; that wait is
         * the caller's, which sees the code. */
        return login_os1_refuse(h, LOGIN_OS1_REPLY_HOP);
    }
    if( h->state == LOGIN_OS1_AWAIT_TAIL )
    {
        if( h->in_len < LOGIN_OS1_TAIL_BYTES )
            return LOGINPROTO_AWAIT_RECV;
        h->net->staff_mod_level = h->in[0];
        h->local_index = (h->in[2] << 8) | h->in[3];
        h->net->member = h->in[4];
        h->net->local_index = h->local_index;
        h->state = LOGIN_OS1_DONE;
        return LOGINPROTO_SUCCESS;
    }
    if( h->state == LOGIN_OS1_DONE )
        return LOGINPROTO_SUCCESS;
    return LOGINPROTO_ERROR;
}

static int
login_os1_local_index(void* handle)
{
    struct LoginOs1* h = handle;

    assert(h);
    return h->local_index;
}

static int
login_os1_reply_code(void* handle)
{
    struct LoginOs1* h = handle;

    assert(h);
    return h->reply_code;
}

static void
login_os1_free(void* handle)
{
    ToriMem_Free(ToriMem_Net(), handle);
}

struct NetLoginVTable const g_login_os1_vtable = {
    .new_ = login_os1_new,
    .recv = login_os1_recv,
    .send = login_os1_send,
    .poll = login_os1_poll,
    .local_index = login_os1_local_index,
    .reply_code = login_os1_reply_code,
    .free_ = login_os1_free,
};
