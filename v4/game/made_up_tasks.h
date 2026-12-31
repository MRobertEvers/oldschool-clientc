#ifndef V4_GAME_MADE_UP_TASKS_H
#define V4_GAME_MADE_UP_TASKS_H

/*
 * Work that is none, to watch the frame under load: --made-up-tasks N[:US]. N Tasks of 20 pieces,
 * each of which burns US microseconds, and for every 600 ms 20 packets-to-be of 100 us on the main
 * strand.
 *
 * To delete: made_up_tasks.{h,c}, a call in game_core.c and one in turn.c, two fields of
 * GameConfig, the switch in platform/config.c.
 */

struct GameCore;

/* Both do nothing if the switch was not given. */
void
MadeUpTasks_Start(struct GameCore* core);
/* In every step, where the packets will come. */
void
MadeUpTasks_Packets(struct GameCore* core);

#endif
