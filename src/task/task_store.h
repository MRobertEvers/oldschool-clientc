#ifndef TASK_STORE_H
#define TASK_STORE_H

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

struct TaskAsked;

struct TaskAskedList
{
    struct TaskAsked* first;
    struct TaskAsked* last;
};

struct TaskStore
{
    /* What was asked for and has not come. */
    struct TaskIdMap asked;
    /* Of it, what nobody reads yet, the oldest first: [urgent]. */
    struct TaskAskedList unread[2];
    /* ANSWERs. */
    struct TaskPort to_loop;
    /* What owners shelved, by key. */
    struct TaskIdMap shelf;
    /* How many keys were asked for, and how many of them were read. */
    int asks;
    int reads;
};

void
TaskStore_Init(struct TaskStore* store);

/* An ASK from `loop`. Takes its parcel. */
void
TaskStore_Ask(
    struct TaskStore* store,
    int loop,
    struct TaskMsg ask);

/* How many keys wait to be read, `urgent` or not. */
int
TaskStore_Unread(
    struct TaskStore const* store,
    int urgent);

/* 1: `*key` is the caller's to read, and TaskStore_Arrive says how that went.
 * 0: there is none. */
int
TaskStore_NextRead(
    struct TaskStore* store,
    int urgent,
    uint64_t* key);

/* 1: this thread's loop alone asked for `key`, so its answer may be lent
 * memory. */
int
TaskStore_OnlyHere(
    struct TaskStore const* store,
    uint64_t key);

/* What reading `key` gave. Takes `parcel`. */
void
TaskStore_Arrive(
    struct TaskStore* store,
    uint64_t key,
    enum TaskStatus status,
    struct TaskParcel* parcel);

/*
 * THE SHELF: `parcel` (taken) is what `key`, one of TASK_KEY_SHELF, answers
 * from now on. For what many tasks read: each loop asks for it once, keeps it
 * and what its tasks make of it, until it is taken down.
 */
void
TaskStore_Shelve(
    struct TaskStore* store,
    uint64_t key,
    struct TaskParcel* parcel);

/* The loops that have it are told by who calls this (TaskHub_Unshelve). */
void
TaskStore_Unshelve(
    struct TaskStore* store,
    uint64_t key);

/* `loop` is gone: nothing it asked for is sent to it. */
void
TaskStore_LoopLost(
    struct TaskStore* store,
    int loop);

void
TaskStore_Clear(struct TaskStore* store);

#endif
