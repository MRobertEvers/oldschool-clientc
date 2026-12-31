#ifndef V4_SESSION_PACKET_NAMES_H
#define V4_SESSION_PACKET_NAMES_H

/* `packet`: enum RevPacketName (net/rev/revpacket.h). For reports; never NULL. */
char const*
Session_GetPacketName(int packet);

#endif
