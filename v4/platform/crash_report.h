#ifndef V4_PLATFORM_CRASH_REPORT_H
#define V4_PLATFORM_CRASH_REPORT_H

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

struct CrashReport;

/* First of all, before anything is said: from here on stderr is written once a frame. */
void
CrashReport_CaptureStderr(void);
/* What was said in this frame. */
void
CrashReport_FlushStderr(void);

/* `directory` NULL: this run leaves nothing, and looks for nothing. `report_to` NULL: nobody.
 * Both outlive it. */
struct CrashReport*
CrashReport_Begin(
    char const* directory,
    char const* report_to);
/* What it is doing: now and then. */
void
CrashReport_SetStatus(
    struct CrashReport* run,
    char const* state);
/* Once a frame: what is being sent goes on. */
void
CrashReport_SendPending(struct CrashReport* run);
void
CrashReport_End(struct CrashReport* run); /* it ended well. NULL is fine */

#endif
