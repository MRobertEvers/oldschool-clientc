#ifndef V4_PLATFORM_WEB_CLIENT_BUS_H
#define V4_PLATFORM_WEB_CLIENT_BUS_H

/* For what the page says between two frames (main_web.c). The game has it with the next frame, in
 * front of that frame's own input. GameCore's bus is not for that: between two pictures the game
 * takes what the server has sent from it, and expects nothing else there. */
struct ToriRS_CmdBus*
WebClient_GetPageBus(void);

#endif
