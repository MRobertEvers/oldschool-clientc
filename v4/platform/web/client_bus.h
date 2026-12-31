#ifndef V4_PLATFORM_WEB_CLIENT_BUS_H
#define V4_PLATFORM_WEB_CLIENT_BUS_H

/* The running client's (main_web.c), for what the page says between two frames. */
struct ToriRS_CmdBus*
WebClient_GetCommandBus(void);

#endif
