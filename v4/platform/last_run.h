#ifndef V4_PLATFORM_LAST_RUN_H
#define V4_PLATFORM_LAST_RUN_H

/*
 * WHAT IS LEFT OF A RUN THAT DIES. While the client runs it has a file, which it writes as memory:
 * so what is in it is there after any death, SIGKILL too. In it: who it is, what it was doing in
 * the last second, and, if a signal ended it, which one, its last words on stderr (an assert's or
 * an abort's reason) and where it was. A run that ends well takes its file away.
 *
 * The next run finds it, says so on one line, and keeps it as died-*.txt. If the manifest names a
 * server for it ([client:args] arg=--report-to, arg=http://host:port/path), that one is sent the
 * report the browser's page sends of a tab that was killed (src/web/torirs_telemetry.js,
 * previous_unclean; tools/web/telemetry_report.py reads both). To nobody else, and to nobody when
 * telemetry is off. What was said in the chat is in neither.
 */

struct LastRun;

/* First of all, before anything is said: from here on stderr is written once a frame. */
void
LastRun_TakeStderr(void);
/* What was said in this frame. */
void
LastRun_FlushStderr(void);

/* `directory` NULL: this run leaves nothing, and looks for nothing. `report_to` NULL: nobody.
 * Both outlive it. */
struct LastRun*
LastRun_Begin(
    char const* directory,
    char const* report_to);
/* What it is doing: now and then. */
void
LastRun_Note(
    struct LastRun* run,
    char const* state);
/* Once a frame: what is being sent goes on. */
void
LastRun_Step(struct LastRun* run);
void
LastRun_End(struct LastRun* run); /* it ended well. NULL is fine */

#endif
