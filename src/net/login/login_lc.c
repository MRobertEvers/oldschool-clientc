#include "login_lc.h"

#include "log/torirs_log.h"
#include "login_lc_messages.h"
#include "login_osrs_messages.h" /* login_osrs_seed_ciphers */
#include "mem/torirs_mem.h"
#include "net/login/login_vtable.h"
#include "net/net.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct LoginProto*
loginproto_new(
    struct Isaac* random_in,
    struct Isaac* random_out,
    struct rsa const* rsa,
    struct GameProtoRevTable const* rev,
    char const* username,
    char const* password)
{
    struct LoginProto* loginproto = ToriMem_Alloc(ToriMem_Net(), sizeof(struct LoginProto));
    assert(rev);
    memset(loginproto, 0, sizeof(struct LoginProto));

    loginproto->random_in = random_in;
    loginproto->random_out = random_out;
    memcpy(&loginproto->rsa, rsa, sizeof(struct rsa));
    loginproto->rev = rev;

    loginproto->out = ringbuf_new(512);
    loginproto->in = ringbuf_new(8192);

    loginproto->username = username;
    loginproto->password = password;

    loginproto->seed_fn = login_lc_default_seed;
    loginproto->seed_user = NULL;

    loginproto->state = LOGINPROTO_SEND_CONNECT;
    loginproto->reply_code = -1;
    return loginproto;
}

void
loginproto_set_seed_fn(
    struct LoginProto* loginproto,
    loginproto_seed_fn seed_fn,
    void* user)
{
    assert(loginproto);
    loginproto->seed_fn = seed_fn ? seed_fn : login_lc_default_seed;
    loginproto->seed_user = user;
}

void
loginproto_set_low_memory(
    struct LoginProto* loginproto,
    int low_memory)
{
    assert(loginproto);
    loginproto->low_memory = low_memory != 0;
}

void
loginproto_set_reconnect(
    struct LoginProto* loginproto,
    int reconnect)
{
    assert(loginproto);
    loginproto->reconnect = reconnect;
}

void
loginproto_free(struct LoginProto* loginproto)
{
    if( !loginproto )
        return;
    if( loginproto->out )
    {
        ringbuf_free(loginproto->out);
        loginproto->out = NULL;
    }
    if( loginproto->in )
    {
        ringbuf_free(loginproto->in);
        loginproto->in = NULL;
    }
    ToriMem_Free(ToriMem_Net(), loginproto);
}

int
loginproto_recv(
    struct LoginProto* loginproto,
    uint8_t* data,
    int size)
{
    if( size <= 0 )
        return 0;
    assert(loginproto);
    assert(data);

    {
        int to_read_cnt = loginproto->await_recv_cnt > size ? size : loginproto->await_recv_cnt;
        ringbuf_write(loginproto->in, data, to_read_cnt);
        loginproto->await_recv_cnt -= to_read_cnt;
        return to_read_cnt;
    }
}

int
loginproto_send(
    struct LoginProto* loginproto,
    uint8_t* out,
    int out_size)
{
    assert(out_size >= 0);
    assert((size_t)out_size >= ringbuf_avail(loginproto->out));
    return ringbuf_read(loginproto->out, out, out_size);
}

/* What the server sends before the request: to the hello, and its seed. */
enum
{
    LOGINPROTO_HELLO_ANSWER_BYTES = 9,
    LOGINPROTO_SEED_BYTES = 8,
};

/* The request, with the seed's last two words from the server's. Returns 0 when
 * it would not encrypt. */
static int
loginproto_send_request(
    struct LoginProto* loginproto,
    uint64_t server_seed)
{
    struct LoginLcRequest const request = {
        .rsa = &loginproto->rsa,
        .rev = loginproto->rev,
        .lowmem = loginproto->low_memory,
        .reconnect = loginproto->reconnect,
        .username = loginproto->username,
        .password = loginproto->password,
        .seed = loginproto->seed,
    };
    int length;

    loginproto->seed_fn(loginproto->seed_user, loginproto->seed);
    login_lc_take_server_seed(server_seed, loginproto->seed);
    length = login_lc_write_request(&request, loginproto->tempout);
    if( length == 0 )
        return 0;
    if( loginproto->reconnect && loginproto->rev->reconnect_kind == NET_RECONNECT_NONE )
        TORIRS_LOG(
            "loginproto: %s has no reconnect handshake; re-establishing as a fresh login\n",
            loginproto->rev->name);
    ringbuf_write(loginproto->out, loginproto->tempout, length);
    login_osrs_seed_ciphers(loginproto->seed, loginproto->random_out, loginproto->random_in);
    return 1;
}

/*
 * Reply 6 is the one worth spelling out. It means "client out of date", but the
 * server also uses it for an invalid RSA block. Revision and jag checksums are
 * not the only possible causes, so the number alone names neither. All-zero
 * checksums are the failure that looks like a version problem and is not: an
 * on-demand boot fills them from the server's own `GET /crc`, so zeros mean
 * that fetch did not happen and the login was doomed before it was sent.
 *
 * Non-zero is NOT proof of a revision mismatch, and saying so was wrong: this
 * server recomputes its nine checksums whenever it repacks, so a repack between
 * the /crc read and this login makes them stale within one boot. Both causes
 * reach here identically and the client cannot tell them apart -- but they want
 * opposite responses, so the message names both and says which to rule out
 * first. A stale-checksum rejection clears on a retry; a revision disagreement
 * does not.
 */
static void
loginproto_log_refusal(
    struct GameProtoRevTable const* rev,
    int reply)
{
    int zero = 1;

    if( reply != 6 )
    {
        TORIRS_ERR("loginproto: login rejected, reply=%d\n", reply);
        return;
    }
    for( int i = 0; i < 9; i++ )
        if( rev->jag_checksum[i] != 0 )
            zero = 0;
    TORIRS_ERR(
        "loginproto: login rejected, reply=6 (client out of "
        "date). Sent revision %d and %s. %s\n",
        rev->client_version,
        zero ? "nine ZERO jag checksums" : "nine non-zero jag checksums",
        zero ? "The checksums were never fetched -- see the /crc "
               "warning above; the server is unreachable or was "
               "not serving when this client booted."
             : "The checksums came from the server, so either the "
               "revision disagrees -- check engine.revision in the "
               "server's data/config/world.json -- or the server "
               "repacked between that read and this login, which "
               "makes them stale. LostCity also returns this reply "
               "for an invalid RSA block; verify the login key.");
}

int
loginproto_poll(struct LoginProto* loginproto)
{
    struct LoginLcAnswer answer;

    if( ringbuf_used(loginproto->out) != 0 )
        return LOGINPROTO_AWAIT_SEND;

    switch( loginproto->state )
    {
    case LOGINPROTO_SEND_CONNECT:
        ringbuf_write(
            loginproto->out,
            loginproto->tempout,
            login_lc_write_hello(loginproto->username, loginproto->tempout));
        loginproto->await_recv_cnt = LOGINPROTO_HELLO_ANSWER_BYTES + LOGINPROTO_SEED_BYTES;
        loginproto->state = LOGINPROTO_SEND_CREDENTIALS;
        return LOGINPROTO_AWAIT_RECV;
    case LOGINPROTO_SEND_CREDENTIALS:
        if( ringbuf_used(loginproto->in) < LOGINPROTO_HELLO_ANSWER_BYTES + LOGINPROTO_SEED_BYTES )
            return LOGINPROTO_AWAIT_RECV;
        ringbuf_read(
            loginproto->in,
            loginproto->tempin,
            LOGINPROTO_HELLO_ANSWER_BYTES + LOGINPROTO_SEED_BYTES);
        /* The answer to the hello is not looked at here. */
        answer = login_lc_read_server_seed(
            loginproto->tempin + LOGINPROTO_HELLO_ANSWER_BYTES, LOGINPROTO_SEED_BYTES);
        if( !loginproto_send_request(loginproto, answer.server_seed) )
        {
            loginproto->state = LOGINPROTO_ERROR;
            return LOGINPROTO_ERROR;
        }
        loginproto->state = LOGINPROTO_LOGIN_RESPONSE;
        loginproto->await_recv_cnt = 1;
        return LOGINPROTO_AWAIT_SEND;
    case LOGINPROTO_LOGIN_RESPONSE:
        if( ringbuf_used(loginproto->in) < 1 )
            return LOGINPROTO_AWAIT_RECV;
        ringbuf_read(loginproto->in, loginproto->tempin, 1);
        loginproto->await_recv_cnt = 0;
        answer = login_lc_read_answer(loginproto->tempin, 1);
        if( answer.kind == LOGIN_LC_ANSWER_NEEDS_MORE )
        {
            /* A 2 has a tail. It is taken before the stream is handed over, or
             * its two bytes desync the ISAAC-framed game stream. */
            loginproto->state = LOGINPROTO_LOGIN_SUCCESS_TAIL;
            loginproto->await_recv_cnt = 2;
            return LOGINPROTO_AWAIT_RECV;
        }
        if( answer.kind == LOGIN_LC_ANSWER_RECONNECT_OK )
        {
            loginproto->state = LOGINPROTO_SUCCESS;
            return LOGINPROTO_SUCCESS;
        }
        /* The code the login screen needs: [login_reply:6] is what a player is
         * shown, and the prose is what the log gets. */
        loginproto_log_refusal(loginproto->rev, answer.code);
        loginproto->reply_code = answer.code;
        loginproto->state = LOGINPROTO_ERROR;
        return LOGINPROTO_AWAIT_RECV;
    case LOGINPROTO_LOGIN_SUCCESS_TAIL:
        if( ringbuf_used(loginproto->in) < 2 )
            return LOGINPROTO_AWAIT_RECV;
        ringbuf_read(loginproto->in, loginproto->tempin + 1, 2);
        answer = login_lc_read_answer(loginproto->tempin, 3);
        assert(answer.kind == LOGIN_LC_ANSWER_OK);
        loginproto->staffmodlevel = answer.staff_mod_level;
        loginproto->await_recv_cnt = 0;
        loginproto->state = LOGINPROTO_SUCCESS;
        return LOGINPROTO_SUCCESS;
    case LOGINPROTO_SUCCESS:
        return LOGINPROTO_SUCCESS;
    case LOGINPROTO_ERROR:
        return LOGINPROTO_ERROR;
    }

    return LOGINPROTO_ERROR;
}

/* ------------------------------------------------------------------------ */
/* The 225 handshake (login_lc.h): its own driver, through a login vtable.  */
/* ------------------------------------------------------------------------ */

enum LoginLc225State
{
    LOGIN_LC225_AWAIT_SEED = 0,
    LOGIN_LC225_AWAIT_REPLY,
    LOGIN_LC225_DONE,
    LOGIN_LC225_ERR,
};

/* The server seed, then the one reply byte: nothing this machine reads is
 * longer. */
#define LOGIN_LC225_SEED_BYTES 8

struct LoginLc225
{
    struct ToriRS_Network* net;
    enum LoginLc225State state;
    char username[64];
    char password[64];
    int32_t seed[4];
    int reply_code;

    uint8_t in[LOGIN_LC225_SEED_BYTES];
    int in_len;

    uint8_t out[LOGIN_LC_WRITTEN_MAX];
    int out_len;
    int out_off;
};

/* What the machine is waiting for, in bytes: the recv side takes no more,
 * because the byte after the reply is the game stream's first. */
static int
login_lc225_wanted(struct LoginLc225 const* h)
{
    if( h->state == LOGIN_LC225_AWAIT_SEED )
        return LOGIN_LC225_SEED_BYTES - h->in_len;
    if( h->state == LOGIN_LC225_AWAIT_REPLY )
        return 1 - h->in_len;
    return 0;
}

static void*
login_lc225_new(
    struct ToriRS_Network* net,
    char const* username,
    char const* password)
{
    struct LoginLc225* h;

    assert(net);
    assert(username);
    assert(password);
    h = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*h));
    assert(h);
    h->net = net;
    h->state = LOGIN_LC225_AWAIT_SEED;
    h->reply_code = -1;
    snprintf(h->username, sizeof(h->username), "%s", username);
    snprintf(h->password, sizeof(h->password), "%s", password);
    login_lc_make_own_seed(net, h->seed);
    return h;
}

/* The block, written once the seed is in (client.login(), 225). */
static int
login_lc225_build(struct LoginLc225* h)
{
    struct LoginLcRequest request = login_lc_request_from(h->net);

    request.username = h->username;
    request.password = h->password;
    request.seed = h->seed;
    /* One version byte: 225 has no escape form. */
    assert(request.rev->client_version > 0);
    assert(request.rev->client_version <= 254);
    login_lc_take_server_seed(login_lc_read_server_seed(h->in, h->in_len).server_seed, h->seed);
    h->out_len = login_lc_write_request(&request, h->out);
    h->out_off = 0;
    if( h->out_len == 0 )
        return 0;
    login_osrs_seed_ciphers(h->seed, h->net->random_out, h->net->random_in);
    return 1;
}

static int
login_lc225_recv(
    void* handle,
    uint8_t const* data,
    int size)
{
    struct LoginLc225* h = handle;
    int take;

    assert(h);
    if( size <= 0 )
        return 0;
    assert(data);
    take = login_lc225_wanted(h);
    if( take > size )
        take = size;
    if( take <= 0 )
        return 0;
    memcpy(h->in + h->in_len, data, (size_t)take);
    h->in_len += take;
    return take;
}

static int
login_lc225_send(
    void* handle,
    uint8_t* out,
    int out_size)
{
    struct LoginLc225* h = handle;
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
login_lc225_poll(void* handle)
{
    struct LoginLc225* h = handle;
    struct LoginLcAnswer answer;

    assert(h);
    if( h->state == LOGIN_LC225_AWAIT_SEED )
    {
        if( h->in_len < LOGIN_LC225_SEED_BYTES )
            return LOGINPROTO_AWAIT_RECV;
        if( !login_lc225_build(h) )
        {
            TORIRS_ERR("loginproto: 225 login block did not encrypt\n");
            h->state = LOGIN_LC225_ERR;
            return LOGINPROTO_ERROR;
        }
        h->in_len = 0;
        h->state = LOGIN_LC225_AWAIT_REPLY;
        return LOGINPROTO_AWAIT_SEND;
    }
    if( h->state == LOGIN_LC225_AWAIT_REPLY )
    {
        answer = login_lc225_read_answer(h->in, h->in_len);
        if( answer.kind == LOGIN_LC_ANSWER_NEEDS_MORE )
            return LOGINPROTO_AWAIT_RECV;
        if( answer.kind == LOGIN_LC_ANSWER_OK )
        {
            h->net->staff_mod_level = answer.staff_mod_level;
            h->state = LOGIN_LC225_DONE;
            return LOGINPROTO_SUCCESS;
        }
        /* The session goes on (client.login, `== 15`): nothing is restated. */
        if( answer.kind == LOGIN_LC_ANSWER_RECONNECT_OK )
        {
            h->state = LOGIN_LC225_DONE;
            return LOGINPROTO_SUCCESS;
        }
        TORIRS_ERR("loginproto: login rejected, reply=%d\n", answer.code);
        h->reply_code = answer.code;
        h->state = LOGIN_LC225_ERR;
        return LOGINPROTO_ERROR;
    }
    if( h->state == LOGIN_LC225_DONE )
        return LOGINPROTO_SUCCESS;
    return LOGINPROTO_ERROR;
}

static int
login_lc225_reply_code(void* handle)
{
    struct LoginLc225* h = handle;

    assert(h);
    return h->reply_code;
}

static void
login_lc225_free(void* handle)
{
    ToriMem_Free(ToriMem_Net(), handle);
}

struct NetLoginVTable const g_login_lc225_vtable = {
    .new_ = login_lc225_new,
    .recv = login_lc225_recv,
    .send = login_lc225_send,
    .poll = login_lc225_poll,
    .reply_code = login_lc225_reply_code,
    .free_ = login_lc225_free,
};
