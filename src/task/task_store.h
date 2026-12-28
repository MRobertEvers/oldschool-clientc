#ifndef COOP_STORE_H
#define COOP_STORE_H

/*
 * STORE: the one asker for the cache's bytes. A key is read once however many
 * loops ask for it, and its answer goes to each of them. What nobody has begun
 * to read is in one of two lists, what somebody waits for now and the rest,
 * and moves to the first when it becomes urgent. The platform reads; this does
 * not know how. It keeps no bytes: each loop's archive does.
 *
 * Uses: idmap, port, parcel, mem.
 */

#include "task/task_idmap.h"
#include "task/task_port.h"

struct CoopAsked;

struct CoopAskedList
{
    struct CoopAsked* first;
    struct CoopAsked* last;
};

struct CoopStore
{
    /* What was asked for and has not come. */
    struct CoopIdMap asked;
    /* Of it, what nobody reads yet, the oldest first: [urgent]. */
    struct CoopAskedList unread[2];
    /* ANSWERs. */
    struct CoopPort to_loop;
    /* What owners shelved, by key. */
    struct CoopIdMap shelf;
    /* How many keys were asked for, and how many of them were read. */
    int asks;
    int reads;
};

void
CoopStore_Init(struct CoopStore* store);

/* An ASK from `loop`. Takes its parcel. */
void
CoopStore_Ask(
    struct CoopStore* store,
    int loop,
    struct CoopMsg ask);

/* How many keys wait to be read, `urgent` or not. */
int
CoopStore_Unread(
    struct CoopStore const* store,
    int urgent);

/* 1: `*key` is the caller's to read, and CoopStore_Arrive says how that went.
 * 0: there is none. */
int
CoopStore_NextRead(
    struct CoopStore* store,
    int urgent,
    uint64_t* key);

/* 1: this thread's loop alone asked for `key`, so its answer may be lent
 * memory. */
int
CoopStore_OnlyHere(
    struct CoopStore const* store,
    uint64_t key);

/* What reading `key` gave. Takes `parcel`. */
void
CoopStore_Arrive(
    struct CoopStore* store,
    uint64_t key,
    enum CoopStatus status,
    struct CoopParcel* parcel);

/*
 * THE SHELF: `parcel` (taken) is what `key`, one of COOP_KEY_SHELF, answers
 * from now on. For what many tasks read: each loop asks for it once, keeps it
 * and what its tasks make of it, until it is taken down.
 */
void
CoopStore_Shelve(
    struct CoopStore* store,
    uint64_t key,
    struct CoopParcel* parcel);

/* The loops that have it are told by who calls this (CoopHub_Unshelve). */
void
CoopStore_Unshelve(
    struct CoopStore* store,
    uint64_t key);

/* `loop` is gone: nothing it asked for is sent to it. */
void
CoopStore_LoopLost(
    struct CoopStore* store,
    int loop);

void
CoopStore_Clear(struct CoopStore* store);

#endif
