#ifndef V4_SCRIPTS_H
#define V4_SCRIPTS_H

/*
 * The machine that runs a client script (CS2): its arguments, its run, and what it says when it
 * fails. Who is to run, and when, is GameCore's (game/listeners.c).
 *
 * A SCRIPT IS A PLAIN CALL that runs to its end. It never waits: what it computes with is in
 * memory, and what it shows is an id that is filled later. All that a script asks of the world
 * outside the VM goes to one function, HostExec, and that is GameCore (game/script_host.c).
 *
 * The old one, CS1, has a module of its own: conditions/.
 */
#include "cs2vm2/cs2vm2_host.h"
#include "game/cs2_call.h"

#include <stdint.h>

struct CS2VM2;
struct CS2VM2_Runtime;
struct CS2VM2_Script;

struct Scripts
{
    struct CS2VM2_Runtime* vms; /* its random numbers are theirs who carry the ops out, too */
    CS2VM2_HostExec_Fn exec;
    void* user;         /* exec's CS2VM_USER(thread) */
    uint64_t run_count; /* so far */
};

/* What ran it: what event_op, event_mousex ... are in its arguments. */
struct ScriptsEvent
{
    int op; /* 1..10 */
    int sub_op;
    int mouse_x;
    int mouse_y;
    int key_code; /* -1: a letter was typed */
    int key_char;
    int drop_component; /* where a thing is dropped */
    int drop_child;
    /* GameCore's to fill in. The component as scripts name it: one that a script made by its layer
     * and its place there. */
    int component;
    int child;
    char const* option; /* event_opbase: the component's; NULL: it is gone */
};

/* The window, as it can ask for it. */
struct ScriptsWindow
{
    int width;
    int height;
    int mode; /* 1 fixed, 2 resizable */
    int default_mode;
};

/* A VM with the script and its arguments, ready for the first instruction. Not from inside a
 * script. */
struct CS2VM2*
Scripts_BeginRun(
    struct Scripts* s,
    struct CS2VM2_Script* script,
    struct RS_CS2Call const* call,
    struct ScriptsEvent const* event,
    struct ScriptsWindow const* window);
/* Runs a prepared script to its end and gives the VM back. */
void
Scripts_RunPrepared(
    struct Scripts* s,
    struct CS2VM2* vm,
    struct RS_CS2Call const* call);
/* Runs a script that takes `value` and returns a number. It may use nothing of the client. */
int
Scripts_CallWithInt(
    struct Scripts const* s,
    struct CS2VM2_Script* script,
    int value);

#endif
