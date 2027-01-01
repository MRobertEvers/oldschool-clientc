#include "login_os1_messages.h"

#include "net/net.h"
#include "net/system_random.h"

#include <assert.h>
#include <rsbuffer.h>
#include <stdlib.h>
#include <string.h>
#include <xteas.h>

enum
{
    /* 2, staffmodlevel, playermod, the slot (2), members. */
    OK_BYTES = 6,
    /* 21, and the wait. */
    HOP_BYTES = 2,
    /* What the client adds to the wait that the server names. */
    HOP_SECONDS_MORE = 3
};

static int32_t g_archive_crcs[LOGIN_OS1_ARCHIVE_COUNT];

void
login_os1_set_archive_crcs(int32_t const* crcs)
{
    assert(crcs);
    memcpy(g_archive_crcs, crcs, sizeof(g_archive_crcs));
}

void
login_os1_make_seed(
    struct ToriRS_Network const* net,
    int32_t seed[4])
{
    uint32_t drawn[4];

    assert(net);
    assert(seed);
    if( net->seed_fn )
    {
        /* The injected source fills two words, as the 2004 logins need; this
         * wire has no server seed, so the other two are derived. */
        net->seed_fn(net->seed_user, seed);
        seed[2] = seed[0] ^ 0x5bd1e995;
        seed[3] = seed[1] ^ 0x1b873593;
        return;
    }
    /* Client.loginPoll: four of (int)(Math.random() * 99999999). */
    SystemRandom_FillBytes(drawn, sizeof(drawn));
    for( int i = 0; i < 4; i++ )
        seed[i] = (int32_t)(drawn[i] % 99999999);
}

/* --- what the client writes ---------------------------------------------- */

struct LoginOs1Request
login_os1_request_from(struct ToriRS_Network* net)
{
    assert(net);
    return (struct LoginOs1Request){
        .rsa = &net->rsa,
        .rev = net->rev,
        .lowmem = net->lowmem,
        .reconnect = net->reconnect,
        .username = net->username,
        .password = net->password,
    };
}

int
login_os1_write_hello(uint8_t* out)
{
    assert(out);
    out[0] = LOGIN_OS1_OP_INIT;
    return 1;
}

/* RSA, as Packet.rsaenc writes it: p2(len) then BigInteger.toByteArray.
 * Returns the bytes written to `out`, or 0 when the block would not encrypt. */
static int
write_encrypted(
    struct rsa* rsa,
    struct RSCache_Buffer const* plain,
    uint8_t* out,
    int size)
{
    uint8_t cipher[520];
    int8_t copy[512];
    int length;
    int lead;

    assert(plain->position <= sizeof(copy));
    memcpy(copy, plain->data, plain->position);
    length = rsa_crypt(rsa, copy, plain->position, cipher + 1, sizeof(cipher) - 1);
    if( length <= 0 )
        return 0;
    /* Positive in two's complement: a set top bit takes a 0 byte in front. */
    lead = cipher[1] & 0x80 ? 1 : 0;
    cipher[0] = 0;
    length += lead;
    if( 2 + length > size )
        return 0;
    out[0] = (uint8_t)(length >> 8);
    out[1] = (uint8_t)length;
    memcpy(out + 2, cipher + 1 - lead, (size_t)length);
    return 2 + length;
}

int
login_os1_write_request(
    struct LoginOs1Request const* request,
    uint8_t* out)
{
    uint8_t secret_bytes[256];
    uint8_t hidden[520];
    uint8_t body_bytes[512];
    struct RSCache_Buffer secret;
    struct RSCache_Buffer body;
    struct RSCache_Buffer block;
    int32_t key[4];
    int hidden_length;

    assert(request);
    assert(request->rsa);
    assert(request->rev);
    assert(request->username);
    assert(request->password);
    assert(request->seed);
    assert(out);
    RSCache_BufferInit(&secret, secret_bytes, sizeof(secret_bytes));
    p1(&secret, LOGIN_OS1_RSA_MAGIC);
    for( int i = 0; i < 4; i++ )
        p4_1234(&secret, request->seed[i]);
    p8_12345678(&secret, (int64_t)0);
    pjstr(&secret, request->password);
    hidden_length = write_encrypted(request->rsa, &secret, hidden, (int)sizeof(hidden));
    if( hidden_length == 0 )
        return 0;

    RSCache_BufferInit(&body, body_bytes, sizeof(body_bytes));
    pjstr(&body, request->username);
    p1(&body, request->lowmem ? 1 : 0);
    for( int i = 0; i < LOGIN_OS1_UID_BYTES; i++ )
        p1(&body, 0);
    for( int i = 0; i < LOGIN_OS1_ARCHIVE_COUNT; i++ )
        p4_1234(&body, g_archive_crcs[i]);
    /* tinyenc: whole 8-byte blocks, any tail left in the clear. */
    memcpy(key, request->seed, sizeof(key));
    xteas_encrypt((char*)body_bytes, (int)body.position, key);

    RSCache_BufferInit(&block, out, LOGIN_OS1_WRITTEN_MAX);
    p1(&block,
       request->reconnect && request->rev->reconnect_kind == NET_RECONNECT_CREDS
           ? LOGIN_OS1_OP_GAMERECONNECT
           : LOGIN_OS1_OP_GAMELOGIN);
    p2_12(&block, 4 + hidden_length + (int)body.position);
    p4_1234(&block, request->rev->client_version);
    pdata(&block, hidden, hidden_length);
    pdata(&block, body_bytes, body.position);
    return (int)block.position;
}

/* --- what the server answers --------------------------------------------- */

struct LoginOs1Answer
login_os1_read_hello_answer(
    uint8_t const* bytes,
    int count)
{
    if( count < 1 )
        return (struct LoginOs1Answer){ .kind = LOGIN_OS1_ANSWER_NEEDS_MORE };
    assert(bytes);
    return (struct LoginOs1Answer){
        .kind = bytes[0] == 0 ? LOGIN_OS1_ANSWER_GO_ON : LOGIN_OS1_ANSWER_REFUSED,
        .used = 1,
        .code = bytes[0],
    };
}

struct LoginOs1Answer
login_os1_read_answer(
    uint8_t const* bytes,
    int count)
{
    struct LoginOs1Answer answer = { .kind = LOGIN_OS1_ANSWER_NEEDS_MORE };

    if( count < 1 )
        return answer;
    assert(bytes);
    answer.code = bytes[0];
    answer.used = 1;
    if( answer.code == LOGIN_OS1_REPLY_OK )
        answer.used = OK_BYTES;
    if( answer.code == LOGIN_OS1_REPLY_HOP )
        answer.used = HOP_BYTES;
    if( count < answer.used )
        return (struct LoginOs1Answer){ .kind = LOGIN_OS1_ANSWER_NEEDS_MORE };
    if( answer.code == LOGIN_OS1_REPLY_OK )
    {
        answer.kind = LOGIN_OS1_ANSWER_OK;
        answer.staff_mod_level = bytes[1];
        answer.local_index = bytes[3] << 8 | bytes[4];
        answer.member = bytes[5];
    }
    else if( answer.code == LOGIN_OS1_REPLY_HOP )
    {
        answer.kind = LOGIN_OS1_ANSWER_HOP;
        answer.wait_seconds = bytes[1] + HOP_SECONDS_MORE;
    }
    else if( answer.code == LOGIN_OS1_REPLY_RECONNECTED )
        answer.kind = LOGIN_OS1_ANSWER_RECONNECT_OK;
    else if( answer.code == LOGIN_OS1_REPLY_RETRY )
        answer.kind = LOGIN_OS1_ANSWER_RETRY;
    else
        answer.kind = LOGIN_OS1_ANSWER_REFUSED;
    return answer;
}
