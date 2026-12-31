#ifndef V4_TEST_BOTH_KINDS_H
#define V4_TEST_BOTH_KINDS_H

/*
 * For a test that has v3 make a world too: v3's sealed kinds for it have the numbers of two of v4's
 * (worker/kinds.h). So this test has both tables, and whoever makes a scheduler for v3 says so
 * first. Included once; this program's TaskKinds is this one.
 */
#include <stdbool.h>

#define k_kinds k_v4_kinds
#define TaskKinds V4Kinds
#define TaskKinds_Prepare V4Kinds_Prepare
#include "platform/worker_kinds.c"
#undef k_kinds
#undef TaskKinds
#undef TaskKinds_Prepare
#define k_kinds k_v3_kinds
#define TaskKinds V3Kinds
#define TaskKinds_Prepare V3Kinds_Prepare
#include "task/kinds/task_kinds.c"
#undef k_kinds
#undef TaskKinds
#undef TaskKinds_Prepare

static bool g_kinds_are_v3s;

struct TaskSealedKind const*
TaskKinds(void);
void
TaskKinds_Prepare(void);

struct TaskSealedKind const*
TaskKinds(void)
{
    return g_kinds_are_v3s ? V3Kinds() : V4Kinds();
}

void
TaskKinds_Prepare(void)
{
    V4Kinds_Prepare();
}

#endif
