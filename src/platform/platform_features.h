#ifndef PLATFORM_FEATURES_H
#define PLATFORM_FEATURES_H

/*
 * THE PLATFORM CHART: what each platform can do that the engine has to know, one row
 * per platform, as data (platform_features.c).
 *
 * Startup reads this build's row, decides, and tells whoever it concerns; a
 * subsystem reads neither the chart nor an #ifdef.
 *
 * It states what the PLATFORM can do. Whether this machine has a core to spare is
 * Platform_Worker_Budget's (platform_worker.h), and whether this run wants a thread is
 * startup's (main/main_boot_worker.c).
 */

/** What the platform's one background thread is good for. */
enum ToriPlatform_WorkerUse
{
    /** Sealed tasks: messages that change owner, nothing shared (platform_worker.h). */
    TORIPLATFORM_WORKER_USE_ENGINE = 1u << 0,
    /** Drawing a frame with the game thread, in its memory (platform_worker_share.h). */
    TORIPLATFORM_WORKER_USE_RENDERER = 1u << 1,
};

struct ToriPlatform_Features
{
    char const* name;
    /** ToriPlatform_WorkerUse bits. */
    unsigned worker_uses;
};

/** This build's row. */
struct ToriPlatform_Features const*
ToriPlatform_Features_Here(void);

/** Every row, `*count` of them. */
struct ToriPlatform_Features const*
ToriPlatform_Features_Chart(int* count);

#endif
