#ifndef V4_GAME_PROTOCOL_TABLE_H
#define V4_GAME_PROTOCOL_TABLE_H

/*
 * THE SERVER'S PROTOCOL: how its packets are laid out is a table of v3's, one for each revision
 * (net/rev/). The Revision has the table's name; GameCore finds the table (GameCore.protocol) and
 * hands it to Session.
 */
struct GameProtoRevTable;
struct Revision;

/* With the client's version that the manifest says. NULL: the revision names no protocol, or one
 * that no table describes. */
struct GameProtoRevTable const*
GameCore_FindProtocolTable(struct Revision const* r);

/* For the platform, before there is a game: what its server is spoken to by, NET_TRANSPORT_TCP or
 * _WS (net/rev/gameproto_revisions.h). -1: as NULL above. */
int
GameCore_FindTransportKind(struct Revision const* r);

#endif
