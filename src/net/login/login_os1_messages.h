#ifndef SRC_NET_LOGIN_LOGIN_OS1_MESSAGES_H
#define SRC_NET_LOGIN_LOGIN_OS1_MESSAGES_H

/*
 * The messages of the login of Old School's launch build (osrs1, Feb 2013), one
 * function each: what the client writes, and what the server answers. They keep
 * nothing between two calls and send nothing: who drives the login (v3's
 * machine in login_os1.c, v4's Task_LoginOsrs1) holds the link, the bytes and
 * where it stands.
 *
 *     client                                  server
 *     login_os1_write_hello
 *                                             login_os1_read_hello_answer
 *     login_os1_write_request
 *                                             login_os1_read_answer
 *
 * The bytes are stated in login_os1.h.
 */

#include "login_os1.h"

#include <stdint.h>

struct GameProtoRevTable;
struct ToriRS_Network;
struct rsa;

/** The largest of what the client writes. */
enum
{
    LOGIN_OS1_WRITTEN_MAX = 1024
};

/** The four words that the session's ciphers run on. All of them are the
 *  client's own. */
void
login_os1_make_seed(
    struct ToriRS_Network const* net,
    int32_t seed[4]);

/** The archives' CRCs as the master index states them, which every request
 *  carries in archive order; zeros until then. Nothing in this tree's servers
 *  checks them. */
void
login_os1_set_archive_crcs(int32_t const* crcs);

/** Everything the request says but those CRCs. Nothing in it is copied. */
struct LoginOs1Request
{
    struct rsa* rsa;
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
struct LoginOs1Request
login_os1_request_from(struct ToriRS_Network* net);

/* Each returns the bytes written; `out` holds LOGIN_OS1_WRITTEN_MAX. */

int
login_os1_write_hello(uint8_t* out);

/** With the RSA step in it. 0: that failed. */
int
login_os1_write_request(
    struct LoginOs1Request const* request,
    uint8_t* out);

enum LoginOs1AnswerKind
{
    /** It is not all here. Nothing of it is used up. */
    LOGIN_OS1_ANSWER_NEEDS_MORE = 0,
    /** To the hello. */
    LOGIN_OS1_ANSWER_GO_ON,
    /** `local_index`, `staff_mod_level`, `member`. The game stream follows. */
    LOGIN_OS1_ANSWER_OK,
    /** A lost session is taken up again; the game stream follows. The client
     *  takes it for a refusal if it asked for a new login. */
    LOGIN_OS1_ANSWER_RECONNECT_OK,
    /** The player has just left another world. The client waits `wait_seconds`
     *  and dials again. */
    LOGIN_OS1_ANSWER_HOP,
    /** The client dials again at once, but only once. */
    LOGIN_OS1_ANSWER_RETRY,
    /** `code` says why. */
    LOGIN_OS1_ANSWER_REFUSED
};

struct LoginOs1Answer
{
    enum LoginOs1AnswerKind kind;
    /** How many bytes it is. What comes behind an OK or a RECONNECT_OK belongs
     *  to the game stream. */
    int used;
    /** Its first byte. */
    int code;
    int wait_seconds;
    int local_index;
    int staff_mod_level;
    int member;
};

struct LoginOs1Answer
login_os1_read_hello_answer(
    uint8_t const* bytes,
    int count);

/** The first `count` bytes since the request was sent. */
struct LoginOs1Answer
login_os1_read_answer(
    uint8_t const* bytes,
    int count);

#endif
