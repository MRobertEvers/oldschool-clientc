#ifndef TASK_STEP_H
#define TASK_STEP_H

/*
 * WHAT A STEP OF A TASK COMES TO: one of three, of every task, on every runner
 * and every thread.
 *
 *   MORE   it could go on, and names its next unit of work or gives way of its
 *          own accord. Whoever steps it decides whether it does.
 *   WAIT   it waits for what it named, and is not stepped before that has come.
 *   DONE   it ended, whatever for: why is beside it, in the task.
 *
 * A step may be a function that returns one of these, or a protothread's body:
 * the values are its macros' own (asyncio.h checks it).
 */
enum ToriRS_TaskStep
{
    TORIRS_STEP_WAIT = 0,
    TORIRS_STEP_MORE = 1,
    TORIRS_STEP_DONE = 3,
};

#endif
