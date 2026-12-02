#ifndef TASKWORKER_KINDS_H
#define TASKWORKER_KINDS_H

/*
 * Every Task_X / TaskWorker_X pair, one line each: what adding a pair touches
 * outside its own files.
 *
 *   TASKWORKER_KIND(UPPER, Camel)
 *
 * names `TASKWORKER_KIND_UPPER` (enum TaskWorker_Kind) and the pair's two rows,
 * `TaskWorker_Threaded_Camel_Type` (struct TaskWorker_Type, its _threaded.c)
 * and `TaskWorker_Inline_Camel_Type` (struct TaskWorker_InlineType, its
 * _inline.c): a pair registers both (taskworker.h).
 * A test build may append rows of its own with -DTASKWORKER_TEST_KINDS=...
 */
#define TASKWORKER_KINDS_REAL                                                                      \
    TASKWORKER_KIND(SOUND_RENDER, SoundRender)                                                     \
    TASKWORKER_KIND(MUSIC_SAMPLE_DECODE, MusicSampleDecode)                                        \
    TASKWORKER_KIND(SOUND_SAMPLE_DECODE, SoundSampleDecode)                                        \
    TASKWORKER_KIND(WORLD_REBUILD, WorldRebuild)                                                   \
    TASKWORKER_KIND(WORLDMAP_DECODE, WorldMapDecode)

#if defined(TASKWORKER_TEST_KINDS)
#define TASKWORKER_KINDS TASKWORKER_KINDS_REAL TASKWORKER_TEST_KINDS
#else
#define TASKWORKER_KINDS TASKWORKER_KINDS_REAL
#endif

#endif
