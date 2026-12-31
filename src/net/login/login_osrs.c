#include "login_osrs.h"

#include "log/torirs_log.h"
#include "login_lc.h" /* LOGINPROTO_SUCCESS / _ERROR / _AWAIT_* + seed_fn */
#include "login_osrs_messages.h"
#include "mem/torirs_mem.h"
#include "net/net.h"
#include "net/pow_sha256.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The handshake, as a state machine, because two of its steps can be reordered
 * by the server: after GAMELOGIN the next byte is either a verdict or a
 * proof-of-work challenge, and the challenge can arrive more than once. What the
 * messages are made of is login_osrs_messages.h's.
 *
 *   SEND_CONNECT  -> op 14
 *   AWAIT_SEED    <- p1 status, p8 sessionId
 *   SEND_LOGIN    -> op 16 with the block from login_osrs_block.h
 *   AWAIT_REPLY   <- one of:
 *                      69 PROOF_OF_WORK  -> solve, op 19, stay in AWAIT_REPLY
 *                       2 OK             -> read the fixed body, done
 *                      <anything else>   -> a numbered refusal
 */
enum login_osrs_login_state
{
    LOGIN_OSRS_SEND_CONNECT = 0,
    LOGIN_OSRS_AWAIT_SEED,
    LOGIN_OSRS_SEND_LOGIN,
    LOGIN_OSRS_AWAIT_REPLY,
    LOGIN_OSRS_DONE,
    LOGIN_OSRS_ERR,
};

struct LoginOsrs
{
    struct ToriRS_Network* net;
    enum login_osrs_login_state state;

    /* The server's rejection byte, kept so the login screen can say which
     * refusal this was. -1 until one arrives. */
    int reply_code;

    int32_t seed[4];
    uint64_t session_id;

    /* The block is bigger than 230's — host platform stats and 23 CRCs — so
     * the staging buffer is sized for the whole thing rather than for a name
     * and a password. */
    uint8_t out[LOGIN_OSRS_WRITTEN_MAX];
    int out_len;
    int out_off;

    /* The local player's slot, from LoginResponse.Ok. There is no UPDATE_PID
     * at this revision, so this is the only statement of it on the wire, and
     * PLAYER_INFO v5 is keyed on it. -1 until the response arrives. */
    int local_index;
    /* LoginResponse.Ok's staffModLevel: 2 is a moderator (the crown). */
    int staff_mod_level;
    /* LoginResponse.Ok's member byte: 1 is a members account. */
    int member;

    /* Inbound accumulator. The shapes it has to hold are the 9-byte seed
     * reply, a var-short proof-of-work challenge, and RECONNECT_OK's
     * var-short GPI init block — which is the largest of the three by far
     * (2047 low-resolution positions at 18 bits each). */
    uint8_t in[LOGIN_OSRS_ANSWER_MAX];
    int in_len;

    /* This handshake announces itself as GAMERECONNECT, presenting
     * `prev_seed` in place of the password. Both are copied off the network
     * struct at construction so the block builder reads one thing. */
    int reconnect;
    int32_t prev_seed[4];

    /* RECONNECT_OK's payload, held for the caller (see
     * NetLoginVTable.reconnect_block). Inside `in`, since nothing else uses the
     * accumulator once the response is complete. */
    uint8_t const* reconnect_block;
    int reconnect_block_len;
};

static int
build_login_block(struct LoginOsrs* h)
{
    struct LoginOsrsRequest request = login_osrs_request_from(h->net);

    request.seed = h->seed;
    request.session_id = h->session_id;
    if( h->reconnect )
        request.prev_seed = h->prev_seed;
    h->out_len = login_osrs_write_request(&request, h->out);
    h->out_off = 0;
    if( h->out_len == 0 )
        return 0;
    login_osrs_seed_ciphers(h->seed, h->net->random_out, h->net->random_in);
    return 1;
}

/*
 * Answer a proof-of-work challenge, all of it here and now.
 *
 * Returns 1 when the reply is staged, 0 when the challenge could not be met --
 * an unknown challenge type, or a difficulty past the attempt bound.
 */
static int
answer_proof_of_work(
    struct LoginOsrs* h,
    struct LoginOsrsAnswer const* asked)
{
    uint64_t result = 0;
    struct pow_sha256_search search;

    if( asked->work.type != 0 )
    {
        TORIRS_ERR("osrs login: unknown proof-of-work type %d\n", asked->work.type);
        return 0;
    }
    pow_sha256_search_begin(
        &search,
        asked->work.version,
        asked->work.difficulty,
        asked->work.salt,
        (size_t)asked->work.salt_len);
    if( !pow_sha256_search_try(&search, LOGIN_OSRS_POW_MAX_ATTEMPTS, &result) )
    {
        TORIRS_LOG(
            "osrs login: proof of work unsolved (v=%d difficulty=%d) after %llu "
            "attempts\n",
            asked->work.version,
            asked->work.difficulty,
            (unsigned long long)LOGIN_OSRS_POW_MAX_ATTEMPTS);
        return 0;
    }
    h->out_len = login_osrs_write_proof_of_work(result, h->out);
    h->out_off = 0;
    TORIRS_LOG(
        "osrs login: proof of work solved (difficulty %d) -> %llu\n",
        asked->work.difficulty,
        (unsigned long long)result);
    return 1;
}

/* --- NetLoginVTable impl ----------------------------------------------- */

static void*
login_osrs_new(struct ToriRS_Network* net, char const* username, char const* password)
{
    struct LoginOsrs* h = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*h));
    h->net = net;
    h->reply_code = -1;
    /* The request is written from the network's own copy of these. */
    assert(username == net->username);
    assert(password == net->password);
    h->state = LOGIN_OSRS_SEND_CONNECT;
    h->local_index = -1;
    /*
     * A reconnect keeps the index it already had: RECONNECT_OK carries no
     * index field (the server is handing back a session, not opening one), so
     * losing it here would leave PLAYER_INFO v5 keyed on -1.
     */
    h->reconnect = login_osrs_can_present_seed(net);
    if( h->reconnect )
    {
        memcpy(h->prev_seed, net->prev_seed, sizeof(h->prev_seed));
        h->local_index = net->local_index;
        h->staff_mod_level = net->staff_mod_level;
        h->member = net->member;
    }
    else if( net->reconnect )
    {
        /* Asked to reconnect with nothing to present: either no prior session,
         * so no seed to authenticate with, or a table that does not claim the
         * seed flavour. Fall back to a fresh GAMELOGIN rather than sending a
         * block the server cannot authenticate. */
        TORIRS_LOG("osrs login: %s; reconnecting as a fresh login\n",
                net->has_prev_seed ? "revision does not use the seed reconnect"
                                   : "no previous seed");
    }
    login_osrs_make_seed(net, h->seed);
    return h;
}

/*
 * Hand what a future reconnect will need back to the network struct.
 *
 * The seed, because GAMERECONNECT presents the previous session's key in
 * place of a password, and the index, because RECONNECT_OK does not restate
 * it. Both are published on success only: a refused handshake has no session
 * worth reclaiming, and overwriting a good seed with its seed would make the
 * next reconnect unauthenticable.
 */
static void
publish_seed(struct LoginOsrs* h)
{
    memcpy(h->net->prev_seed, h->seed, sizeof(h->net->prev_seed));
    h->net->has_prev_seed = 1;
    h->net->local_index = h->local_index;
    h->net->staff_mod_level = h->staff_mod_level;
    h->net->member = h->member;
}

/* All that an answer changes. Returns 0 when the login has come to its end. */
static int
take_answer(
    struct LoginOsrs* h,
    struct LoginOsrsAnswer const* answer)
{
    if( answer->kind == LOGIN_OSRS_ANSWER_PROOF_OF_WORK )
    {
        if( answer_proof_of_work(h, answer) )
            return 1; /* for the verdict (or, in principle, for another challenge) */
        h->state = LOGIN_OSRS_ERR;
    }
    else if( answer->kind == LOGIN_OSRS_ANSWER_OK )
    {
        h->staff_mod_level = answer->staff_mod_level;
        h->local_index = answer->local_index;
        h->member = answer->member;
        TORIRS_LOG("osrs login: OK, local player index %d\n", answer->local_index);
        h->state = LOGIN_OSRS_DONE;
        publish_seed(h);
    }
    else if( answer->kind == LOGIN_OSRS_ANSWER_RECONNECT_OK )
    {
        /* `local_index` was carried over at construction. The player-info init
         * block is held here and applied by the caller once the index has been
         * restated (see reconnect_block). */
        h->reconnect_block = answer->player_info;
        h->reconnect_block_len = answer->player_info_len;
        TORIRS_LOG(
            "osrs login: RECONNECT_OK, %d byte player-info init, index %d\n",
            answer->player_info_len,
            h->local_index);
        h->state = LOGIN_OSRS_DONE;
        publish_seed(h);
    }
    else if( answer->kind == LOGIN_OSRS_ANSWER_TOO_LARGE )
    {
        TORIRS_ERR(
            "osrs login: %s payload too large (%d)\n",
            answer->code == OSRS_LOGINRES_RECONNECT_OK ? "RECONNECT_OK" : "proof-of-work",
            answer->used);
        h->state = LOGIN_OSRS_ERR;
    }
    else
    {
        TORIRS_ERR("osrs login: rejected reply=%d\n", answer->code);
        if( answer->code == OSRS_LOGINRES_CLIENT_OUT_OF_DATE && !h->net->login_stock )
            TORIRS_ERR(
                "osrs login: refused, game updated: client said %s/%s, as its "
                "revconfig says; the world's log line says what its stamp says "
                "(or which CRCs differ)\n",
                h->net->rev->name,
                h->net->pack_revconfig);
        h->reply_code = answer->code;
        h->state = LOGIN_OSRS_ERR;
    }
    return 0;
}

static int
login_osrs_recv(
    void* handle,
    uint8_t const* data,
    int size)
{
    struct LoginOsrs* h = handle;
    struct LoginOsrsAnswer answer;
    int off = 0;

    if( size == 0 )
        return 0;
    if( h->state == LOGIN_OSRS_AWAIT_SEED )
    {
        while( h->in_len < 9 && off < size )
            h->in[h->in_len++] = data[off++];
        answer = login_osrs_read_session_id(h->in, h->in_len);
        if( answer.kind == LOGIN_OSRS_ANSWER_NEEDS_MORE )
            return off;
        if( answer.kind == LOGIN_OSRS_ANSWER_NO_SESSION )
        {
            TORIRS_ERR("osrs login: connect rejected status=%d\n", answer.code);
            h->state = LOGIN_OSRS_ERR;
            return off;
        }
        h->session_id = answer.session_id;
        h->in_len = 0;
        h->state = LOGIN_OSRS_SEND_LOGIN; /* poll builds the block */
        return off;
    }
    if( h->state != LOGIN_OSRS_AWAIT_REPLY )
        return 0; /* nothing to consume in the other states */

    /* Accumulate; nothing is consumed until a whole message is present. */
    do
    {
        while( h->in_len < (int)sizeof(h->in) && off < size )
            h->in[h->in_len++] = data[off++];
        answer = login_osrs_read_answer(h->in, h->in_len);
        if( answer.kind == LOGIN_OSRS_ANSWER_NEEDS_MORE )
            return off;
        if( !take_answer(h, &answer) )
            break;
        /* One answer is staged at a time: what is behind the challenge is read
         * with the next bytes. */
        memmove(h->in, h->in + answer.used, (size_t)(h->in_len - answer.used));
        h->in_len -= answer.used;
    } while( off < size );
    if( h->state != LOGIN_OSRS_DONE )
        return off;
    /*
     * On an embed pipe the login burst is already sitting behind this response
     * in the same read. Those bytes must NOT be counted as consumed here:
     * login_free drops h->in, and the server's ISAAC has already stepped
     * through them. Returning only the response's size leaves the burst for
     * gameproto with both ciphers at step 0. `in` is kept (a reconnect's block
     * lives in it) and freed with the handle.
     */
    off -= h->in_len - answer.used;
    h->in_len = answer.used;
    return off;
}

static int
login_osrs_send(void* handle, uint8_t* out, int out_size)
{
    struct LoginOsrs* h = handle;
    int avail = h->out_len - h->out_off;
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
login_osrs_poll(void* handle)
{
    struct LoginOsrs* h = handle;
    switch( h->state )
    {
    case LOGIN_OSRS_SEND_CONNECT:
        h->out_len = login_osrs_write_hello(h->out);
        h->out_off = 0;
        h->state = LOGIN_OSRS_AWAIT_SEED;
        return LOGINPROTO_AWAIT_RECV;
    case LOGIN_OSRS_AWAIT_SEED:
        return LOGINPROTO_AWAIT_RECV;
    case LOGIN_OSRS_SEND_LOGIN:
        if( !build_login_block(h) )
        {
            h->state = LOGIN_OSRS_ERR;
            return LOGINPROTO_ERROR;
        }
        h->state = LOGIN_OSRS_AWAIT_REPLY;
        return LOGINPROTO_AWAIT_RECV;
    case LOGIN_OSRS_AWAIT_REPLY:
        return LOGINPROTO_AWAIT_RECV;
    case LOGIN_OSRS_DONE:
        return LOGINPROTO_SUCCESS;
    case LOGIN_OSRS_ERR:
    default:
        return LOGINPROTO_ERROR;
    }
}

static void
login_osrs_free(void* handle)
{
    ToriMem_Free(ToriMem_Net(), handle);
}

static int
login_osrs_local_index(void* handle)
{
    struct LoginOsrs* h = handle;
    return h ? h->local_index : -1;
}

static uint8_t const*
login_osrs_reconnect_block(void* handle, int* out_len)
{
    struct LoginOsrs* h = handle;

    if( !h || h->reconnect_block_len <= 0 )
        return NULL;
    if( out_len )
        *out_len = h->reconnect_block_len;
    return h->reconnect_block;
}

static int
login_osrs_reply_code(void* handle)
{
    struct LoginOsrs* h = handle;
    assert(h);
    return h->reply_code;
}

struct NetLoginVTable const g_login_osrs_vtable = {
    .new_ = login_osrs_new,
    .local_index = login_osrs_local_index,
    .reconnect_block = login_osrs_reconnect_block,
    .recv = login_osrs_recv,
    .send = login_osrs_send,
    .poll = login_osrs_poll,
    .reply_code = login_osrs_reply_code,
    .free_ = login_osrs_free,
};
