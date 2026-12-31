#ifndef V4_PLATFORM_STATUS_REPORT_H
#define V4_PLATFORM_STATUS_REPORT_H

/*
 * What the page "Status" of the client's settings shows, as far as the platform knows it: the
 * frames' times, the memory and whose it is, the network's bytes, the renderer and its GPU, the
 * sound device, the background thread. The game says when the page is open and when it wants a
 * measurement (GameCore_GetStatusRequest), and is handed it (GameCore_SetClientStatus).
 *
 * IT IS THERE ONLY WHILE THE PAGE IS OPEN. Before that nothing is counted: so the frames of the
 * chart begin with its opening. The measuring is v3's (perf/client_monitor.h), which reads what the
 * client and the system keep anyway. Two things it has to count, and while it is closed neither is:
 * the bytes of the network, by another table of functions in the transport, and how long the
 * background thread is at work, by another table in that thread's loop.
 */
#include <stdbool.h>
#include <stdint.h>

struct FrameHistory;
struct NetTransport;
struct PlatformSound;
struct RendererRun;
struct StatusReport;
struct ToriPlatform_WorkerThread;
struct ToriRS_ClientMonitor;

/* What is asked. All of it outlives the report. */
struct StatusSources
{
    struct NetTransport* transport;           /* NULL: no server is at the other end */
    struct ToriPlatform_WorkerThread* worker; /* NULL: this run has none */
    struct PlatformSound* sound;              /* NULL: there is no device, or */
    bool is_silent;                           /* none is wanted */
    struct RendererRun const* renderer_run;
};

/* One at a time: v3's measuring is one for the process. */
struct StatusReport*
StatusReport_Start(struct StatusSources const* sources);
void
StatusReport_Stop(struct StatusReport* report); /* NULL is fine */

/* Each frame, when its picture is out: what comes after that is the Tasks', and waiting. */
void
StatusReport_AddFrame(
    struct StatusReport* report,
    uint64_t began_us,
    uint64_t end_us,
    bool drew);
/* Good until the next one. A rate is between two measurements: the first has none, and says so. */
struct ToriRS_ClientMonitor const*
StatusReport_MeasureClient(
    struct StatusReport* report,
    uint64_t now_us);
struct FrameHistory const*
StatusReport_GetFrames(struct StatusReport const* report);

#endif
