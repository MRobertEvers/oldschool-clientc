#ifndef TORIBENCH_REPORT_H
#define TORIBENCH_REPORT_H

/* Turns several processes' results into scores, error bars and an answer. */

#include <stdbool.h>
#include <stdio.h>

#define TB_PROCESSES_MAX 15

struct TbReport;

struct TbReport*
tb_report_new(void);

void
tb_report_free(struct TbReport* report);

/** Read one process's R and T lines. False when a line is not understood. */
bool
tb_report_read(struct TbReport* report, FILE* in, int process);

/** Whether every job has either a clear winner or as clear a tie as more
 *  processes would give. */
bool
tb_report_settled(const struct TbReport* report);

/** `heading` is printed as it is: machine, clock, pinning. */
void
tb_report_print(struct TbReport* report, const char* heading, bool every_kernel);

bool
tb_report_json(struct TbReport* report, const char* heading, const char* path);

#endif
