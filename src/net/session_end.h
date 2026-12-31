#ifndef SRC_NET_SESSION_END_H
#define SRC_NET_SESSION_END_H

/*
 * How a session the player or the server chose to end gets ended: a logout
 * the player asked for, and a move to another world the server ordered.
 *
 * A logout is a request, not an ending. The click raises it; the next logic
 * tick drains it, after the button's IF_BUTTON is already in the outbound
 * ring, and arms a 250-cycle (5 s) window. What ends the session is the
 * server: its LOGOUT_WITHREASON (or LOGOUT) packet, which the client obeys at
 * once. A connection that is lost INSIDE the window is read as the logout
 * too -- the server, or the network, ended it -- and the client goes to the
 * title screen instead of redialling. The window running out ends nothing: a
 * logout the server refused (combat) leaves the player in the world, and a
 * connection lost after that is an ordinary lost connection. With no session
 * in the game stream there is nobody to wait for, and the request is the
 * ending.
 *
 * That is the rev-239 client's logoutTimer (client.field865): set to 250 by
 * the CS2 logout op and CS1 clientCode 205 on every click, counted down by
 * one per in-game cycle (client.java:8873, method2036), and read once, by the
 * connection-lost routine (Statics.method6722: above 0, log out; else
 * reconnect).
 *
 * A LOGOUT_TRANSFER packet names the world the session moves to. It is parked
 * here and taken once, at the head of the next frame, so the session is not
 * torn down in the middle of the packet pipeline that is still running it.
 *
 * Nothing here opens, reads or closes a socket, and nothing here prints. The
 * caller says whether a session is up, performs the action that comes back
 * (ending the session, closing it to log in to the hop's world), and logs
 * what it did.
 */

#include <stdbool.h>

/**
 * The window a logout request opens, in logic cycles: 250, five seconds. The
 * rev-239 client's logoutTimer value, counted down one per in-game cycle
 * (SessionEnd_Cycle).
 */
#define SESSION_END_LOGOUT_WAIT_CYCLES 250

struct SessionEnd
{
    /**
     * The player asked to leave, and the request has not been acted on yet.
     *
     * Deferred rather than done at the click, so the button's own IF_BUTTON is
     * already in the outbound ring when the wait below is armed behind it --
     * the server hears the request instead of a bare FIN. Raised by the CS1
     * logout clientCode and by the CS2 host's LOGOUT opcode, drained by
     * SessionEnd_Step.
     */
    int logout_requested;
    /**
     * Logic cycles left in the window that request opened.
     *
     * Non-zero means the request is on the wire and the session has NOT ended:
     * the world is still up, the player is still in it, and the screen has not
     * changed. A lost connection now is the logout. Counted down by
     * SessionEnd_Cycle; reaching 0 ends nothing (@see
     * SESSION_END_LOGOUT_WAIT_CYCLES).
     */
    int logout_wait_cycles;
    /** A LOGOUT_TRANSFER executed and has not been taken yet. */
    int hop_pending;
    /** The world it moves the session to; meaningful while hop_pending. */
    int hop_world;
};

/** What the caller has to go and do after SessionEnd_Step. */
enum SessionEndAction
{
    /** Nothing: no request, or a request while the wait is already armed. */
    SESSION_END_IDLE = 0,
    /** The request was drained and the wait for the server's answer armed. */
    SESSION_END_WAIT_ARMED,
    /** No session to answer the request: end it now. */
    SESSION_END_LOGOUT,
};

/** No request, no wait, no hop. What a session that ended leaves behind. */
void
SessionEnd_Reset(struct SessionEnd* end);

/** The player asked to leave. Drained by the next SessionEnd_Step. */
void
SessionEnd_RequestLogout(struct SessionEnd* end);

/**
 * Drain the logout request, once per logic tick, and say what to do about it.
 *
 * `session_up` is whether a session in the game stream is there to answer
 * the request. A second request while the window is open opens it again from
 * 250, as the reference's every click does; its IF_BUTTON goes out beside the
 * first one's.
 */
enum SessionEndAction
SessionEnd_Step(
    struct SessionEnd* end,
    bool session_up);

/** One in-game logic cycle: the window closes by one. Nothing happens when
 *  it reaches 0. */
void
SessionEnd_Cycle(struct SessionEnd* end);

/**
 * The player has asked to leave and the session has not ended: the window is
 * open, or the request is still undrained. A closed socket now is the
 * logout, not a lost connection.
 */
bool
SessionEnd_LogoutPending(struct SessionEnd const* end);

/** A LOGOUT_TRANSFER moves the session to `world`. A later one replaces it. */
void
SessionEnd_Hop(
    struct SessionEnd* end,
    int world);

/**
 * Take the parked hop, once. True and `*out_world` filled when there was one;
 * false and `*out_world` untouched when there was not.
 */
bool
SessionEnd_TakeHop(
    struct SessionEnd* end,
    int* out_world);

#endif /* SRC_NET_SESSION_END_H */
