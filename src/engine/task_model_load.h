#ifndef ENGINE_TASK_MODEL_LOAD_H
#define ENGINE_TASK_MODEL_LOAD_H

struct CacheProvider;
struct ToriRS_Task;

/** Load `model_id` into `provider`, whose sealed tasks (`task_workers`) decode it. NULL:
 *  it is there. */
struct ToriRS_Task*
CreateTask_SealedModelLoad(
    struct CacheProvider* provider,
    int model_id);

#endif
