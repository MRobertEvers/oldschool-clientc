#ifndef CS2_HARNESS_H
#define CS2_HARNESS_H

/*
 * Cross-client CS2 harness: run a shared case list and write one artifact per
 * case, matching Deobfuscator/instr/src/CS2Harness.java byte for byte in shape
 * so tools/perf/cs2_trace_diff.py can align the two instruction streams.
 *
 * Off unless TORIRS_CS2_HARNESS names a case file.
 */

struct RS_CS2Host;
struct TaskRunner;
struct App;

/**
 * How the harness captures a frame.
 *
 * Passed in rather than reached for: this file has no business knowing how the
 * client renders, and the renderer has no business knowing about the harness.
 * A case that asks for a screenshot gets one written beside its artifact.
 */
typedef void (*CS2Harness_Shot_Fn)(void* user, char const* path);

/**
 * How the harness runs what it posted: the client's drain of the main queue
 * (App_MainQueueDrain), which also steps the loads a parked script waits for.
 * Passed in for the same reason as the shot: the game layer does not know
 * the App. Called with `drain_user`.
 */
typedef void (*CS2Harness_Drain_Fn)(void* user);

/** Returns the number of cases run. Each case's script is posted on the
 *  host's main queue (RS_CS2_RunScript) and run by `drain`. */
int
CS2Harness_Run(
    struct RS_CS2Host* host,
    CS2Harness_Drain_Fn drain,
    void* drain_user,
    char const* cases_path,
    char const* out_dir,
    CS2Harness_Shot_Fn shot,
    void* shot_user);

#endif /* CS2_HARNESS_H */
