#ifndef SRC_TORIRSSERVER_WIRE_OSRS1_PROTS_H
#define SRC_TORIRSSERVER_WIRE_OSRS1_PROTS_H

/*
 * Revision osrs1 (the 16 Feb 2013 launch client): the canonical name this
 * server writes each server->client prot as, and reads each client->server
 * prot as. Opcodes, sizes and prot names are RSProt's
 * (3rd/rsprot/gen/osrs1_prot.h, from spec/tables/osrs1.ini); the lookups are
 * wire/core/wire_prot.h.
 *
 * Started from `tools/rsprot_gen_rev.py 1` and then kept by hand, because the
 * generator's name matching was made for the modern tables and gets this one
 * wrong in both directions:
 *
 *  - it leaves out every prot whose osrs1 name differs from the canonical one
 *    (REBUILD_NORMAL is SERVER_REBUILD_NORMAL with an _OS1 layout, NPC_INFO,
 *    UPDATE_STAT, LOC_ADD_CHANGE, MAP_PROJANIM, IF_SETEVENTS, IF_SETMODEL,
 *    MIDI_SONG, CAM_MOVETO / CAM_LOOKAT, UNSET_MAP_FLAG; and inbound the whole
 *    pre-IF_BUTTONX world: OPLOCn / OPNPCn / OPOBJn, OPHELDn, INV_BUTTONn,
 *    IF_BUTTON1..10, OPHELDU / OPHELDT, MOVE_OPCLICK);
 *  - it maps rows for which RSProt has no osrs1 codec (UPDATE_FRIENDLIST,
 *    UPDATE_IGNORELIST, the friends-chat prots, MESSAGE_FRIENDCHANNEL,
 *    LOC_MERGE): a canonical name mapped to an opcode with no writer would be
 *    refused at send anyway, but an unmapped one is reported as what it is,
 *    a packet this revision cannot carry yet;
 *  - it maps the client's IF_BUTTOND (opcode 22, twelve bytes, no codec) to
 *    INV_BUTTOND, where the inventory drag the client really sends is opcode
 *    2 (IF_BUTTOND_RS, nine bytes).
 *
 * Two canonical names share one opcode where osrs1 has one packet for both:
 * MIDI_SONG_STOP is MIDI_SONG 65535 and NPC_INFO_LARGE is the one NPC_INFO.
 * LOGOUT_WITHREASON is absent: ToriRSServer_SendLogout asks for it and sends
 * the plain LOGOUT (no reason byte at this revision) when the table says no.
 */

#include "3rd/rsprot/gen/osrs1_prot.h"
#include "net/rev/pktnames.h"
#include "torirsserver/wire/core/wire_prot.h"

/* clang-format off */
static const struct WireProtName g_osrs1_server_names[] = {
    { RSPROT_OSRS1_SERVER_UPDATE_RUNWEIGHT,                      PKT_NAME_UPDATE_RUNWEIGHT },
    { RSPROT_OSRS1_SERVER_LOC_ANIM,                              PKT_NAME_LOC_ANIM },
    { RSPROT_OSRS1_SERVER_LOC_DEL,                               PKT_NAME_LOC_DEL },
    { RSPROT_OSRS1_SERVER_CAM_SHAKE,                             PKT_NAME_CAM_SHAKE },
    { RSPROT_OSRS1_SERVER_MAP_ANIM,                              PKT_NAME_MAP_ANIM },
    { RSPROT_OSRS1_SERVER_REBUILD_NORMAL,                        PKT_NAME_REBUILD_NORMAL },
    { RSPROT_OSRS1_SERVER_IF_SETANGLE,                           PKT_NAME_IF_SETANGLE },
    { RSPROT_OSRS1_SERVER_UPDATE_INV_FULL,                       PKT_NAME_UPDATE_INV_FULL },
    { RSPROT_OSRS1_SERVER_MAP_PROJANIM,                          PKT_NAME_MAP_PROJANIM },
    { RSPROT_OSRS1_SERVER_UPDATE_RUNENERGY,                      PKT_NAME_UPDATE_RUNENERGY },
    { RSPROT_OSRS1_SERVER_IF_SETEVENTS,                          PKT_NAME_IF_SETEVENTS },
    { RSPROT_OSRS1_SERVER_IF_SETSCROLLPOS,                       PKT_NAME_IF_SETSCROLLPOS },
    { RSPROT_OSRS1_SERVER_MIDI_JINGLE,                           PKT_NAME_MIDI_JINGLE },
    { RSPROT_OSRS1_SERVER_IF_SETNPCHEAD,                         PKT_NAME_IF_SETNPCHEAD },
    { RSPROT_OSRS1_SERVER_UPDATE_ZONE_FULL_FOLLOWS,              PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS },
    { RSPROT_OSRS1_SERVER_RESET_ANIMS,                           PKT_NAME_RESET_ANIMS },
    { RSPROT_OSRS1_SERVER_IF_SETHIDE,                            PKT_NAME_IF_SETHIDE },
    { RSPROT_OSRS1_SERVER_IF_SETPOSITION,                        PKT_NAME_IF_SETPOSITION },
    { RSPROT_OSRS1_SERVER_MESSAGE_PRIVATE,                       PKT_NAME_MESSAGE_PRIVATE },
    { RSPROT_OSRS1_SERVER_IF_CLOSESUB,                           PKT_NAME_IF_CLOSESUB },
    { RSPROT_OSRS1_SERVER_VARP_SMALL,                            PKT_NAME_VARP_SMALL },
    { RSPROT_OSRS1_SERVER_UPDATE_ZONE_PARTIAL_FOLLOWS,           PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS },
    { RSPROT_OSRS1_SERVER_RUNCLIENTSCRIPT,                       PKT_NAME_RUNCLIENTSCRIPT },
    { RSPROT_OSRS1_SERVER_FRIENDLIST_LOADED,                     PKT_NAME_FRIENDLIST_LOADED },
    { RSPROT_OSRS1_SERVER_UPDATE_REBOOT_TIMER,                   PKT_NAME_UPDATE_REBOOT_TIMER },
    { RSPROT_OSRS1_SERVER_MESSAGE_GAME,                          PKT_NAME_MESSAGE_GAME },
    { RSPROT_OSRS1_SERVER_IF_SETOBJECT,                          PKT_NAME_IF_SETOBJECT },
    { RSPROT_OSRS1_SERVER_OBJ_COUNT,                             PKT_NAME_OBJ_COUNT },
    { RSPROT_OSRS1_SERVER_VARP_SYNC,                             PKT_NAME_VARP_SYNC },
    { RSPROT_OSRS1_SERVER_PLAYER_INFO,                           PKT_NAME_PLAYER_INFO },
    { RSPROT_OSRS1_SERVER_IF_CLEARINV,                           PKT_NAME_IF_CLEARINV },
    { RSPROT_OSRS1_SERVER_VARP_RESET,                            PKT_NAME_VARP_RESET },
    { RSPROT_OSRS1_SERVER_UPDATE_ZONE_PARTIAL_ENCLOSED,          PKT_NAME_UPDATE_ZONE_PARTIAL_ENCLOSED },
    { RSPROT_OSRS1_SERVER_CHAT_FILTER_SETTINGS,                  PKT_NAME_CHAT_FILTER_SETTINGS },
    { RSPROT_OSRS1_SERVER_IF_OPENTOP,                            PKT_NAME_IF_OPENTOP },
    { RSPROT_OSRS1_SERVER_LOC_ADD_CHANGE,                        PKT_NAME_LOC_ADD_CHANGE },
    { RSPROT_OSRS1_SERVER_HINT_ARROW,                            PKT_NAME_HINT_ARROW },
    { RSPROT_OSRS1_SERVER_SET_PLAYER_OP,                         PKT_NAME_SET_PLAYER_OP },
    { RSPROT_OSRS1_SERVER_NPC_INFO,                              PKT_NAME_NPC_INFO },
    { RSPROT_OSRS1_SERVER_NPC_INFO,                              PKT_NAME_NPC_INFO_LARGE },
    { RSPROT_OSRS1_SERVER_CAM_MOVETO,                            PKT_NAME_CAM_MOVETO },
    { RSPROT_OSRS1_SERVER_IF_SETPLAYERHEAD,                      PKT_NAME_IF_SETPLAYERHEAD },
    { RSPROT_OSRS1_SERVER_UPDATE_INV_STOPTRANSMIT,               PKT_NAME_UPDATE_INV_STOP_TRANSMIT },
    { RSPROT_OSRS1_SERVER_OBJ_ADD,                               PKT_NAME_OBJ_ADD },
    { RSPROT_OSRS1_SERVER_IF_SETANIM,                            PKT_NAME_IF_SETANIM },
    { RSPROT_OSRS1_SERVER_VARP_LARGE,                            PKT_NAME_VARP_LARGE },
    { RSPROT_OSRS1_SERVER_IF_OPENSUB,                            PKT_NAME_IF_OPENSUB },
    { RSPROT_OSRS1_SERVER_MINIMAP_TOGGLE,                        PKT_NAME_MINIMAP_TOGGLE },
    { RSPROT_OSRS1_SERVER_IF_SETTEXT,                            PKT_NAME_IF_SETTEXT },
    { RSPROT_OSRS1_SERVER_CAM_RESET,                             PKT_NAME_CAM_RESET },
    { RSPROT_OSRS1_SERVER_SOUND_AREA,                            PKT_NAME_SOUND_AREA },
    { RSPROT_OSRS1_SERVER_OBJ_DEL,                               PKT_NAME_OBJ_DEL },
    { RSPROT_OSRS1_SERVER_UPDATE_STAT,                           PKT_NAME_UPDATE_STAT },
    { RSPROT_OSRS1_SERVER_MIDI_SONG,                             PKT_NAME_MIDI_SONG },
    { RSPROT_OSRS1_SERVER_MIDI_SONG,                             PKT_NAME_MIDI_SONG_STOP },
    { RSPROT_OSRS1_SERVER_IF_SETROTATESPEED,                     PKT_NAME_IF_SETROTATESPEED },
    { RSPROT_OSRS1_SERVER_UPDATE_INV_PARTIAL,                    PKT_NAME_UPDATE_INV_PARTIAL },
    { RSPROT_OSRS1_SERVER_LOGOUT,                                PKT_NAME_LOGOUT },
    { RSPROT_OSRS1_SERVER_CAM_LOOKAT,                            PKT_NAME_CAM_LOOKAT },
    { RSPROT_OSRS1_SERVER_SYNTH_SOUND,                           PKT_NAME_SYNTH_SOUND },
    { RSPROT_OSRS1_SERVER_IF_SETCOLOUR,                          PKT_NAME_IF_SETCOLOUR },
    { RSPROT_OSRS1_SERVER_IF_SETMODEL,                           PKT_NAME_IF_SETMODEL },
};

static const struct WireProtName g_osrs1_client_names[] = {
    { RSPROT_OSRS1_CLIENT_INV_BUTTOND,                           PKTOUT_NAME_INV_BUTTOND },
    { RSPROT_OSRS1_CLIENT_INV_BUTTON1,                           PKTOUT_NAME_INV_BUTTON1 },
    { RSPROT_OSRS1_CLIENT_INV_BUTTON2,                           PKTOUT_NAME_INV_BUTTON2 },
    { RSPROT_OSRS1_CLIENT_INV_BUTTON3,                           PKTOUT_NAME_INV_BUTTON3 },
    { RSPROT_OSRS1_CLIENT_INV_BUTTON4,                           PKTOUT_NAME_INV_BUTTON4 },
    { RSPROT_OSRS1_CLIENT_INV_BUTTON5,                           PKTOUT_NAME_INV_BUTTON5 },
    { RSPROT_OSRS1_CLIENT_OPHELD1,                               PKTOUT_NAME_OPHELD1 },
    { RSPROT_OSRS1_CLIENT_OPHELD2,                               PKTOUT_NAME_OPHELD2 },
    { RSPROT_OSRS1_CLIENT_OPHELD3,                               PKTOUT_NAME_OPHELD3 },
    { RSPROT_OSRS1_CLIENT_OPHELD4,                               PKTOUT_NAME_OPHELD4 },
    { RSPROT_OSRS1_CLIENT_OPHELD5,                               PKTOUT_NAME_OPHELD5 },
    { RSPROT_OSRS1_CLIENT_OPHELDU,                               PKTOUT_NAME_OPHELDU },
    { RSPROT_OSRS1_CLIENT_OPHELDT,                               PKTOUT_NAME_OPHELDT },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON1,                            PKTOUT_NAME_IF_BUTTON1 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON2,                            PKTOUT_NAME_IF_BUTTON2 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON3,                            PKTOUT_NAME_IF_BUTTON3 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON4,                            PKTOUT_NAME_IF_BUTTON4 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON5,                            PKTOUT_NAME_IF_BUTTON5 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON6,                            PKTOUT_NAME_IF_BUTTON6 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON7,                            PKTOUT_NAME_IF_BUTTON7 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON8,                            PKTOUT_NAME_IF_BUTTON8 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON9,                            PKTOUT_NAME_IF_BUTTON9 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON10,                           PKTOUT_NAME_IF_BUTTON10 },
    { RSPROT_OSRS1_CLIENT_IF_BUTTON,                             PKTOUT_NAME_IF_BUTTON },
    { RSPROT_OSRS1_CLIENT_IF_BUTTONT,                            PKTOUT_NAME_IF_BUTTONT },
    { RSPROT_OSRS1_CLIENT_OPLOC1,                                PKTOUT_NAME_OPLOC1 },
    { RSPROT_OSRS1_CLIENT_OPLOC2,                                PKTOUT_NAME_OPLOC2 },
    { RSPROT_OSRS1_CLIENT_OPLOC3,                                PKTOUT_NAME_OPLOC3 },
    { RSPROT_OSRS1_CLIENT_OPLOC4,                                PKTOUT_NAME_OPLOC4 },
    { RSPROT_OSRS1_CLIENT_OPLOC5,                                PKTOUT_NAME_OPLOC5 },
    { RSPROT_OSRS1_CLIENT_OPLOC6,                                PKTOUT_NAME_OPLOC6 },
    { RSPROT_OSRS1_CLIENT_OPLOCT,                                PKTOUT_NAME_OPLOCT },
    { RSPROT_OSRS1_CLIENT_OPLOCU,                                PKTOUT_NAME_OPLOCU },
    { RSPROT_OSRS1_CLIENT_OPNPC1,                                PKTOUT_NAME_OPNPC1 },
    { RSPROT_OSRS1_CLIENT_OPNPC2,                                PKTOUT_NAME_OPNPC2 },
    { RSPROT_OSRS1_CLIENT_OPNPC3,                                PKTOUT_NAME_OPNPC3 },
    { RSPROT_OSRS1_CLIENT_OPNPC4,                                PKTOUT_NAME_OPNPC4 },
    { RSPROT_OSRS1_CLIENT_OPNPC5,                                PKTOUT_NAME_OPNPC5 },
    { RSPROT_OSRS1_CLIENT_OPNPC6,                                PKTOUT_NAME_OPNPC6 },
    { RSPROT_OSRS1_CLIENT_OPNPCT,                                PKTOUT_NAME_OPNPCT },
    { RSPROT_OSRS1_CLIENT_OPNPCU,                                PKTOUT_NAME_OPNPCU },
    { RSPROT_OSRS1_CLIENT_OPOBJ1,                                PKTOUT_NAME_OPOBJ1 },
    { RSPROT_OSRS1_CLIENT_OPOBJ2,                                PKTOUT_NAME_OPOBJ2 },
    { RSPROT_OSRS1_CLIENT_OPOBJ3,                                PKTOUT_NAME_OPOBJ3 },
    { RSPROT_OSRS1_CLIENT_OPOBJ4,                                PKTOUT_NAME_OPOBJ4 },
    { RSPROT_OSRS1_CLIENT_OPOBJ5,                                PKTOUT_NAME_OPOBJ5 },
    { RSPROT_OSRS1_CLIENT_OPOBJ6,                                PKTOUT_NAME_OPOBJ6 },
    { RSPROT_OSRS1_CLIENT_OPOBJT,                                PKTOUT_NAME_OPOBJT },
    { RSPROT_OSRS1_CLIENT_OPOBJU,                                PKTOUT_NAME_OPOBJU },
    { RSPROT_OSRS1_CLIENT_OPPLAYER1,                             PKTOUT_NAME_OPPLAYER1 },
    { RSPROT_OSRS1_CLIENT_OPPLAYER2,                             PKTOUT_NAME_OPPLAYER2 },
    { RSPROT_OSRS1_CLIENT_OPPLAYER3,                             PKTOUT_NAME_OPPLAYER3 },
    { RSPROT_OSRS1_CLIENT_OPPLAYER4,                             PKTOUT_NAME_OPPLAYER4 },
    { RSPROT_OSRS1_CLIENT_OPPLAYER5,                             PKTOUT_NAME_OPPLAYER5 },
    { RSPROT_OSRS1_CLIENT_OPPLAYER6,                             PKTOUT_NAME_OPPLAYER6 },
    { RSPROT_OSRS1_CLIENT_OPPLAYER7,                             PKTOUT_NAME_OPPLAYER7 },
    { RSPROT_OSRS1_CLIENT_OPPLAYER8,                             PKTOUT_NAME_OPPLAYER8 },
    { RSPROT_OSRS1_CLIENT_OPPLAYERT,                             PKTOUT_NAME_OPPLAYERT },
    { RSPROT_OSRS1_CLIENT_OPPLAYERU,                             PKTOUT_NAME_OPPLAYERU },
    { RSPROT_OSRS1_CLIENT_MOVE_GAMECLICK,                        PKTOUT_NAME_MOVE_GAMECLICK },
    { RSPROT_OSRS1_CLIENT_MOVE_MINIMAPCLICK,                     PKTOUT_NAME_MOVE_MINIMAPCLICK },
    { RSPROT_OSRS1_CLIENT_MOVE_OPCLICK,                          PKTOUT_NAME_MOVE_OPCLICK },
    { RSPROT_OSRS1_CLIENT_RESUME_P_COUNTDIALOG,                  PKTOUT_NAME_RESUME_P_COUNTDIALOG },
    { RSPROT_OSRS1_CLIENT_RESUME_P_STRINGDIALOG,                 PKTOUT_NAME_RESUME_P_STRINGDIALOG },
    { RSPROT_OSRS1_CLIENT_RESUME_P_NAMEDIALOG,                   PKTOUT_NAME_RESUME_P_NAMEDIALOG },
    { RSPROT_OSRS1_CLIENT_RESUME_PAUSEBUTTON,                    PKTOUT_NAME_RESUME_PAUSEBUTTON },
    { RSPROT_OSRS1_CLIENT_CLOSE_MODAL,                           PKTOUT_NAME_CLOSE_MODAL },
    { RSPROT_OSRS1_CLIENT_IDK_SAVEDESIGN,                        PKTOUT_NAME_IDK_SAVEDESIGN },
    { RSPROT_OSRS1_CLIENT_CLIENT_CHEAT,                          PKTOUT_NAME_CLIENT_CHEAT },
    { RSPROT_OSRS1_CLIENT_IDLE,                                  PKTOUT_NAME_IDLE_TIMER },
    { RSPROT_OSRS1_CLIENT_NO_TIMEOUT,                            PKTOUT_NAME_NO_TIMEOUT },
    { RSPROT_OSRS1_CLIENT_EVENT_MOUSE_MOVE,                      PKTOUT_NAME_EVENT_MOUSE_MOVE },
    { RSPROT_OSRS1_CLIENT_EVENT_APPLET_FOCUS,                    PKTOUT_NAME_EVENT_APPLET_FOCUS },
    { RSPROT_OSRS1_CLIENT_MAP_BUILD_COMPLETE,                    PKTOUT_NAME_MAP_BUILD_COMPLETE },
    { RSPROT_OSRS1_CLIENT_MESSAGE_PUBLIC,                        PKTOUT_NAME_MESSAGE_PUBLIC },
    { RSPROT_OSRS1_CLIENT_MESSAGE_PRIVATE,                       PKTOUT_NAME_MESSAGE_PRIVATE },
    { RSPROT_OSRS1_CLIENT_SET_CHATFILTERSETTINGS,                PKTOUT_NAME_CHAT_SETMODE },
    { RSPROT_OSRS1_CLIENT_FRIENDLIST_ADD,                        PKTOUT_NAME_FRIENDLIST_ADD },
    { RSPROT_OSRS1_CLIENT_FRIENDLIST_DEL,                        PKTOUT_NAME_FRIENDLIST_DEL },
    { RSPROT_OSRS1_CLIENT_IGNORELIST_ADD,                        PKTOUT_NAME_IGNORELIST_ADD },
    { RSPROT_OSRS1_CLIENT_IGNORELIST_DEL,                        PKTOUT_NAME_IGNORELIST_DEL },
    { RSPROT_OSRS1_CLIENT_SEND_SNAPSHOT,                         PKTOUT_NAME_SEND_SNAPSHOT },
};
/* clang-format on */

static const struct WireProtTable g_osrs1_prots = {
    rsprot_osrs1_server, RSPROT_OSRS1_SERVER_COUNT,
    rsprot_osrs1_client, RSPROT_OSRS1_CLIENT_COUNT,
    g_osrs1_server_names, (int)(sizeof(g_osrs1_server_names) / sizeof(g_osrs1_server_names[0])),
    g_osrs1_client_names, (int)(sizeof(g_osrs1_client_names) / sizeof(g_osrs1_client_names[0])),
    NULL, 0,
};

#endif
