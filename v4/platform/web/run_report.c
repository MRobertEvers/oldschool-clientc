/* platform/crash_report.h, as much as there is of it: the page has the console, and it says what
 * the client died of (client.js). */
#include "platform/crash_report.h"

#include <stdio.h>

void
CrashReport_FlushStderr(void)
{
    fflush(stderr);
}
