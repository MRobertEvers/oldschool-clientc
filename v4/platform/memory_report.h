#ifndef V4_PLATFORM_MEMORY_REPORT_H
#define V4_PLATFORM_MEMORY_REPORT_H

/* One line on stderr: how much memory this process uses now, and the most it ever did, in the
 * numbers by which this system judges a program. At the end of a run, while the game is still
 * there. */
void
MemoryReport_PrintUsage(void);

#endif
