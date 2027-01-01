#ifndef SRC_NET_LOGIN_LOGIN_LC_MESSAGES_H
#define SRC_NET_LOGIN_LOGIN_LC_MESSAGES_H

/*
 * The 2004 logins' messages, one function each: what the client writes, and
 * what the server answers. They keep nothing between two calls and send
 * nothing: who drives the login (v3's machines in login_lc.c, v4's
 * Task_LoginLostCity) holds the link, the bytes and where it stands.
 *
 *     client (rs245_2, rs254, rs289)          server
 *     login_lc_write_hello
 *                                             login_lc_read_hello_answer
 *                                             login_lc_read_server_seed
 *     login_lc_write_request
 *                                             login_lc_read_answer
 *
 * rs225 is older: nobody says hello, the server's seed comes by itself as soon
 * as the link is up, and the answer is a single byte (login_lc225_read_answer).
 *
 * Read off the clients: LostCity_JavaClient branches 225, 245.2 and 254,
 * Client.login(); the 289 web client is the same.
 */

#include <stdint.h>

struct GameProtoRevTable;
struct ToriRS_Network;
struct rsa;

/** The largest of what the client writes. */
enum
{
    LOGIN_LC_WRITTEN_MAX = 512
};

/** The client's two words of the seed, from the system. A loginproto_seed_fn. */
void
login_lc_default_seed(
    void* user,
    int32_t* seed);

/** The same two, from the network's seed function if it has one. */
void
login_lc_make_own_seed(
    struct ToriRS_Network const* net,
    int32_t seed[4]);

/** The other two are the server's. */
void
login_lc_take_server_seed(
    uint64_t server_seed,
    int32_t seed[4]);

/** Everything the request says. Nothing in it is copied. */
struct LoginLcRequest
{
    struct rsa const* rsa;
    /** The version and the nine archives' checksums. */
    struct GameProtoRevTable const* rev;
    int lowmem;
    /** A lost session is to be taken up again: GAMERECONNECT, if the revision
     *  has that. All else is as in a new login, the password too. */
    int reconnect;
    char const* username;
    char const* password;
    int32_t const* seed;
};

/** What `net` knows of it: all but the seed. */
struct LoginLcRequest
login_lc_request_from(struct ToriRS_Network const* net);

/* Each returns the bytes written; `out` holds LOGIN_LC_WRITTEN_MAX. */

/** It names the login server that the account is on, by its name. */
int
login_lc_write_hello(
    char const* username,
    uint8_t* out);

/** With the RSA step in it. 0: that failed. */
int
login_lc_write_request(
    struct LoginLcRequest const* request,
    uint8_t* out);

enum LoginLcAnswerKind
{
    /** It is not all here. Nothing of it is used up. */
    LOGIN_LC_ANSWER_NEEDS_MORE = 0,
    /** To the hello: the server's seed follows. */
    LOGIN_LC_ANSWER_GO_ON,
    /** `server_seed`. */
    LOGIN_LC_ANSWER_SERVER_SEED,
    /** `staff_mod_level`. The game stream follows. */
    LOGIN_LC_ANSWER_OK,
    /** A lost session is taken up again. The game stream follows. */
    LOGIN_LC_ANSWER_RECONNECT_OK,
    /** The client dials again after LOGIN_LC_TRY_AGAIN_SECONDS. */
    LOGIN_LC_ANSWER_TRY_AGAIN,
    /** The player has just left another world. login_lc_read_hop_seconds reads
     *  what follows; the client waits so long and dials again. */
    LOGIN_LC_ANSWER_HOP,
    /** `code` says why. */
    LOGIN_LC_ANSWER_REFUSED
};

#define LOGIN_LC_TRY_AGAIN_SECONDS 2

struct LoginLcAnswer
{
    enum LoginLcAnswerKind kind;
    /** How many bytes it is. What comes behind an OK or a RECONNECT_OK belongs
     *  to the game stream. */
    int used;
    /** The byte that decided it: of every kind but SERVER_SEED. */
    int code;
    uint64_t server_seed;
    int staff_mod_level;
};

/** Eight bytes of nothing, and one that says whether the login goes on. */
struct LoginLcAnswer
login_lc_read_hello_answer(
    uint8_t const* bytes,
    int count);

struct LoginLcAnswer
login_lc_read_server_seed(
    uint8_t const* bytes,
    int count);

/** The first `count` bytes since the request was sent. */
struct LoginLcAnswer
login_lc_read_answer(
    uint8_t const* bytes,
    int count);

/** The same of rs225. */
struct LoginLcAnswer
login_lc225_read_answer(
    uint8_t const* bytes,
    int count);

/** Behind a HOP: how long the client waits. -1: it is not here. */
int
login_lc_read_hop_seconds(
    uint8_t const* bytes,
    int count);

#endif
