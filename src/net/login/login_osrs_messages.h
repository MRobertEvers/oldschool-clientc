#ifndef SRC_NET_LOGIN_LOGIN_OSRS_MESSAGES_H
#define SRC_NET_LOGIN_LOGIN_OSRS_MESSAGES_H

/*
 * The OSRS login's messages, one function each: what the client writes, and
 * what the server answers. They keep nothing between two calls and send
 * nothing: who drives the login (v3's machine in login_osrs.c, v4's
 * Task_Login) holds the link, the bytes and where it stands.
 *
 *     client                                  server
 *     login_osrs_write_hello
 *                                             login_osrs_read_session_id
 *     login_osrs_write_request
 *                                             login_osrs_read_answer: a proof
 *     (net/pow_sha256.h's search)             of work is wanted, or the end
 *     login_osrs_write_proof_of_work
 *                                             login_osrs_read_answer, again
 *
 * The request's byte layout is net/login/login_osrs_block.h.
 */

#include "login_osrs_block.h"

#include <stdint.h>

struct GameProtoRevTable;
struct Isaac;
struct ToriRS_Network;
struct rsa;

/** The largest of what the client writes, and the largest answer that it can
 *  read: RECONNECT_OK's player-info block. */
enum
{
    LOGIN_OSRS_WRITTEN_MAX = 4096,
    LOGIN_OSRS_ANSWER_MAX = 8192
};

/** Bound on the proof-of-work search. Live OldSchool asks for 18 bits, i.e.
 *  ~260k hashes on average; ten million is roughly 5 bits of headroom and still
 *  finishes in seconds, so a difficulty nobody planned for fails loudly instead
 *  of wedging the connection. */
#define LOGIN_OSRS_POW_MAX_ATTEMPTS 10000000ull

/** Four words that the session's ciphers run on: two from the network's seed
 *  function if it has one, the rest from the system (net/system_random.h). */
void
login_osrs_make_seed(
    struct ToriRS_Network const* net,
    int32_t seed[4]);

/** Both ciphers at step 0 of `seed`: the client's own, and the server's, which
 *  runs on seed + 50. */
void
login_osrs_seed_ciphers(
    int32_t const seed[4],
    struct Isaac* client_to_server,
    struct Isaac* server_to_client);

/** Everything the request says. Nothing in it is copied. */
struct LoginOsrsRequest
{
    struct rsa* rsa;
    struct GameProtoRevTable const* rev;
    /** The ToriRS agreement's other name (login_osrs_block.h). */
    char const* pack_revconfig;
    /** A client that is not this tree's: no agreement, no control frames. */
    int stock;
    int lowmem;
    int client_type;
    int platform_type;
    /** By index; count 0: not known, the revision table's are sent. */
    uint32_t const* archive_crc;
    int archive_crc_count;

    char const* username;
    char const* password;
    /** What the password is: OSRS_LOGIN_AUTH_PASSWORD or _TOKEN. */
    int auth_type;

    int32_t const* seed;
    uint64_t session_id;
    /** The four words the lost session ran on: a GAMERECONNECT, which presents
     *  them in place of the password. NULL: a new login. */
    int32_t const* prev_seed;
    /** With prev_seed: this client has nothing of that session any more, so the
     *  server is to say everything anew. */
    int holds_no_state;
    /** All four words of `seed` are the system's (torirs_control.h). Never said
     *  by a stock login. */
    int has_system_seed;
};

/** What `net` knows of it: all but the seeds and the session's id. */
struct LoginOsrsRequest
login_osrs_request_from(struct ToriRS_Network* net);

/** 1 when a login that takes a lost session up again can present its seed: it
 *  is one, there is a seed, and the revision has that handshake. */
int
login_osrs_can_present_seed(struct ToriRS_Network const* net);

/* Each returns the bytes written; `out` holds LOGIN_OSRS_WRITTEN_MAX. */

int
login_osrs_write_hello(uint8_t* out);

/** With the RSA step in it. 0: that failed. */
int
login_osrs_write_request(
    struct LoginOsrsRequest const* request,
    uint8_t* out);

int
login_osrs_write_proof_of_work(
    uint64_t result,
    uint8_t* out);

enum LoginOsrsAnswerKind
{
    /** It is not all here. Nothing of it is used up. */
    LOGIN_OSRS_ANSWER_NEEDS_MORE = 0,
    /** To the hello: `session_id`. */
    LOGIN_OSRS_ANSWER_SESSION_ID,
    /** To the hello: no login is taken (`code`). */
    LOGIN_OSRS_ANSWER_NO_SESSION,
    /** `work`; the answer to it is awaited, and then there is another one. */
    LOGIN_OSRS_ANSWER_PROOF_OF_WORK,
    /** `local_index`, `staff_mod_level`, `member`. */
    LOGIN_OSRS_ANSWER_OK,
    /** `player_info`: a lost session is taken up again. */
    LOGIN_OSRS_ANSWER_RECONNECT_OK,
    /** `code` says why. */
    LOGIN_OSRS_ANSWER_REFUSED,
    /** None that can be: longer than LOGIN_OSRS_ANSWER_MAX. */
    LOGIN_OSRS_ANSWER_TOO_LARGE
};

struct LoginOsrsAnswer
{
    enum LoginOsrsAnswerKind kind;
    /**
     * How many bytes it is. What comes behind an OK or a RECONNECT_OK belongs
     * to the game stream, whose cipher the server has already stepped through:
     * it may be in the same read, and is not the login's to swallow.
     */
    int used;
    int code;
    uint64_t session_id;
    struct
    {
        /** 0, SHA-256, is the only one that exists. */
        int type;
        int version;
        /** Leading zero bits. */
        int difficulty;
        /** Inside the bytes that were read; no zero need follow it. OldSchool's
         *  is a thousand characters. */
        char const* salt;
        int salt_len;
    } work;
    /** The player's slot, which no later packet states; a RECONNECT_OK does not
     *  restate it. */
    int local_index;
    /** 2 is a moderator (the crown). */
    int staff_mod_level;
    /** 1 is a members account. */
    int member;
    /** The player table's first state, inside the bytes that were read. */
    uint8_t const* player_info;
    int player_info_len;
};

/** The first `count` bytes since the hello was sent. */
struct LoginOsrsAnswer
login_osrs_read_session_id(
    uint8_t const* bytes,
    int count);

/** The first `count` bytes since the request was sent, or since the last proof
 *  of work's. */
struct LoginOsrsAnswer
login_osrs_read_answer(
    uint8_t const* bytes,
    int count);

/** UPDATE_UID192: what the next request sends in its uuid field (deob
 *  client.java field1171). The deob also keeps it on disk; this copy lasts as
 *  long as the program. */
void
login_osrs_set_uid192(uint8_t const* data);

#endif
