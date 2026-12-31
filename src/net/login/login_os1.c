/* The osrs1 login driver: login_os1.h states the wire. */
#include "login_os1.h"

#include "log/torirs_log.h"
#include "login_lc.h" /* LOGINPROTO_SUCCESS / _ERROR / _AWAIT_* */
#include "login_os1_messages.h"
#include "login_osrs_messages.h" /* login_osrs_seed_ciphers */
#include "mem/torirs_mem.h"
#include "net/net.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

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

/* Behind the reply byte: of a 2 staffmodlevel, playermod, the slot (2) and
 * members; of a 21 the wait. */
#define LOGIN_OS1_TAIL_BYTES 5
#define LOGIN_OS1_HOP_BYTES 1

struct LoginOs1
{
    struct ToriRS_Network* net;
    enum LoginOs1State state;
    char username[64];
    char password[64];
    int32_t seed[4];
    int reply_code;
    int local_index;

    /* An answer, from its reply byte on. */
    uint8_t in[8];
    int in_len;

    uint8_t out[LOGIN_OS1_WRITTEN_MAX];
    int out_len;
    int out_off;
};

/* How many bytes the machine waits for: recv takes no more, since the byte
 * after the last one is the game stream's. */
static int
login_os1_wanted(struct LoginOs1 const* h)
{
    if( h->state == LOGIN_OS1_AWAIT_INIT || h->state == LOGIN_OS1_AWAIT_REPLY )
        return 1 - h->in_len;
    if( h->state == LOGIN_OS1_AWAIT_HOP )
        return 1 + LOGIN_OS1_HOP_BYTES - h->in_len;
    if( h->state == LOGIN_OS1_AWAIT_TAIL )
        return 1 + LOGIN_OS1_TAIL_BYTES - h->in_len;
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
    login_os1_make_seed(net, h->seed);
    return h;
}

static int
login_os1_build(struct LoginOs1* h)
{
    struct LoginOs1Request request = login_os1_request_from(h->net);

    request.username = h->username;
    request.password = h->password;
    request.seed = h->seed;
    h->out_len = login_os1_write_request(&request, h->out);
    h->out_off = 0;
    if( h->out_len == 0 )
        return 0;
    login_osrs_seed_ciphers(h->seed, h->net->random_out, h->net->random_in);
    memcpy(h->net->prev_seed, h->seed, sizeof(h->seed));
    h->net->has_prev_seed = 1;
    return 1;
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

/* The answer to the request, as far as it is here. */
static int
login_os1_take_answer(struct LoginOs1* h)
{
    struct LoginOs1Answer const answer = login_os1_read_answer(h->in, h->in_len);

    if( answer.kind == LOGIN_OS1_ANSWER_NEEDS_MORE )
    {
        if( h->in_len > 0 && h->in[0] == LOGIN_OS1_REPLY_OK )
            h->state = LOGIN_OS1_AWAIT_TAIL;
        else if( h->in_len > 0 )
        {
            /* Known before the wait is: the server may hang up in between. */
            h->reply_code = h->in[0];
            h->state = LOGIN_OS1_AWAIT_HOP;
        }
        return LOGINPROTO_AWAIT_RECV;
    }
    if( answer.kind == LOGIN_OS1_ANSWER_OK )
    {
        h->local_index = answer.local_index;
        h->net->local_index = answer.local_index;
        h->net->staff_mod_level = answer.staff_mod_level;
        h->net->member = answer.member;
        h->state = LOGIN_OS1_DONE;
        return LOGINPROTO_SUCCESS;
    }
    if( answer.kind == LOGIN_OS1_ANSWER_RECONNECT_OK && h->net->reconnect )
    {
        /* reconnectDone: the session goes on; no slot is restated. */
        h->state = LOGIN_OS1_DONE;
        return LOGINPROTO_SUCCESS;
    }
    /* A HOP and a RETRY too: whether to wait and to dial again is the caller's,
     * which sees the code. */
    return login_os1_refuse(h, answer.code);
}

static int
login_os1_poll(void* handle)
{
    struct LoginOs1* h = handle;
    struct LoginOs1Answer answer;

    assert(h);
    if( h->state == LOGIN_OS1_SEND_INIT )
    {
        h->out_len = login_os1_write_hello(h->out);
        h->out_off = 0;
        h->state = LOGIN_OS1_AWAIT_INIT;
        return LOGINPROTO_AWAIT_SEND;
    }
    if( h->state == LOGIN_OS1_AWAIT_INIT )
    {
        answer = login_os1_read_hello_answer(h->in, h->in_len);
        if( answer.kind == LOGIN_OS1_ANSWER_NEEDS_MORE )
            return LOGINPROTO_AWAIT_RECV;
        h->in_len = 0;
        if( answer.kind == LOGIN_OS1_ANSWER_REFUSED )
            return login_os1_refuse(h, answer.code);
        if( !login_os1_build(h) )
        {
            TORIRS_ERR("loginproto: osrs1 login block did not encrypt\n");
            h->state = LOGIN_OS1_ERR;
            return LOGINPROTO_ERROR;
        }
        h->state = LOGIN_OS1_AWAIT_REPLY;
        return LOGINPROTO_AWAIT_SEND;
    }
    if( h->state == LOGIN_OS1_AWAIT_REPLY || h->state == LOGIN_OS1_AWAIT_HOP ||
        h->state == LOGIN_OS1_AWAIT_TAIL )
        return login_os1_take_answer(h);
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
