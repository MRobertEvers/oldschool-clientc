#ifndef V4_GAME_BACKGROUND_PART_H
#define V4_GAME_BACKGROUND_PART_H

/*
 * GameCore's part for what is done beside it: the platform's facts (platform_features.h), and what
 * sealed tasks (worker/kinds.h) are to find: the words of the cache on the shelf, and the records
 * of this thread's own library, for those that run here and for what the background thread's has
 * not. Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;

/* The platform has a thread that takes sealed tasks, and the player lets it be used. */
bool
GameCore_HasWorker(struct GameCore const* core);
/* First in a GameCore_Step: the player's switch, which a script or a plugin may have set. Off, it
 * holds at once. On, for a client that was started without a thread, only at the next start. */
void
GameCore_CheckWorkerSetting(struct GameCore* core);

/* In the startup, once the revision is known: from here on reads can go away. */
void
GameCore_ShareCacheWithWorker(struct GameCore* core);
/* Once Configs has its provider: from here on a map can be made. */
void
GameCore_OpenLibrary(struct GameCore* core);
/* Before GameCoreScheduler_Clear, and after it. */
void
GameCore_CloseLibrary(struct GameCore* core);
void
GameCore_FreeLibrary(struct GameCore* core);

#endif
