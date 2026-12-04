#ifndef SRC_NET_REV_PKTNAMES_H
#define SRC_NET_REV_PKTNAMES_H

/*
 * Canonical (revision-independent) packet names.
 *
 * Wire opcodes differ per server build (lc245_2 vs lc254) but the payload
 * layout of a given packet NAME is identical across the builds this client
 * targets. The parser, exec layer, and outbound builders all key on these
 * names; only the per-revision tables (net/rev/<rev>/packetin.h,
 * packetout.h) know wire numbers. GameProtoRevTable.packetin_code maps
 * wire -> name, .packetin_wire / .packetout_code map name -> wire.
 *
 * The inbound set is the authoritative LostCity_Server (rev 254)
 * ServerGameProt list plus its zone sub-packets; lc245_2 covers a subset
 * (its table simply has no row for names it lacks).
 */

enum GameProtoPktName
{
    PKT_NAME_NONE = 0,

    /* interfaces */
    PKT_NAME_IF_OPENCHAT,
    PKT_NAME_IF_OPENMAIN_SIDE,
    PKT_NAME_IF_CLOSE,
    PKT_NAME_IF_SETTAB,
    PKT_NAME_IF_SETTAB_ACTIVE,
    PKT_NAME_IF_OPENMAIN,
    PKT_NAME_IF_OPENSIDE,
    PKT_NAME_IF_OPENOVERLAY,

    /* modern gameframe interfaces (rev-230 openTop/openSub, targetComponent-uid
     * mount model): a root group is opened as the tree root and sub-interfaces
     * mount into a component slot addressed by a packed (parent<<16|child) uid. */
    PKT_NAME_IF_OPENTOP,
    PKT_NAME_IF_OPENSUB,
    PKT_NAME_IF_CLOSESUB,
    /** Move a mounted sub from one component slot to another (RSProt op 42). */
    PKT_NAME_IF_MOVESUB,
    /** Atomic revision-239 root + mounts + dual-word event-range snapshot. */
    PKT_NAME_IF_RESYNC_V2,
    /** Clear the item array embedded directly in an old-style component. */
    PKT_NAME_IF_CLEARINV,

    /* interface mutators */
    PKT_NAME_IF_SETCOLOUR,
    PKT_NAME_IF_SETHIDE,
    PKT_NAME_IF_SETEVENTS,
    PKT_NAME_IF_SETOBJECT,
    PKT_NAME_IF_SETMODEL,
    PKT_NAME_IF_SETANIM,
    PKT_NAME_IF_SETPLAYERHEAD,
    PKT_NAME_IF_SETTEXT,
    PKT_NAME_IF_SETNPCHEAD,
    PKT_NAME_IF_SETPOSITION,
    PKT_NAME_IF_SETSCROLLPOS,
    /** Rotate a model component automatically around its X/Y axes. */
    PKT_NAME_IF_SETROTATESPEED,
    /** Set a model component's camera angles and zoom. */
    PKT_NAME_IF_SETANGLE,
    /** Render one of the active NPC head slots in a model component. */
    PKT_NAME_IF_SETNPCHEAD_ACTIVE,
    /** Mutate one aspect of a component's player-composition model. */
    PKT_NAME_IF_SETPLAYERMODEL_BASECOLOUR,
    PKT_NAME_IF_SETPLAYERMODEL_BODYTYPE,
    PKT_NAME_IF_SETPLAYERMODEL_OBJ,
    PKT_NAME_IF_SETPLAYERMODEL_SELF,

    /* tutorial */
    PKT_NAME_TUT_FLASH,
    PKT_NAME_TUT_OPEN,

    /* inventory */
    PKT_NAME_UPDATE_INV_STOP_TRANSMIT,
    PKT_NAME_UPDATE_INV_FULL,
    PKT_NAME_UPDATE_INV_PARTIAL,

    /* camera */
    PKT_NAME_CAM_LOOKAT,
    PKT_NAME_CAM_SHAKE,
    PKT_NAME_CAM_MOVETO,
    PKT_NAME_CAM_RESET,

    /* entity info command streams */
    PKT_NAME_NPC_INFO,
    PKT_NAME_PLAYER_INFO,

    /* tracking */
    PKT_NAME_FINISH_TRACKING,
    PKT_NAME_ENABLE_TRACKING,

    /* social / chat */
    PKT_NAME_MESSAGE_GAME,
    PKT_NAME_UPDATE_IGNORELIST,
    PKT_NAME_CHAT_FILTER_SETTINGS,
    PKT_NAME_MESSAGE_PRIVATE,
    PKT_NAME_UPDATE_FRIENDLIST,
    PKT_NAME_FRIENDLIST_LOADED,

    /* misc */
    PKT_NAME_UNSET_MAP_FLAG,
    PKT_NAME_UPDATE_RUNWEIGHT,
    PKT_NAME_HINT_ARROW,
    PKT_NAME_UPDATE_REBOOT_TIMER,
    PKT_NAME_UPDATE_STAT,
    PKT_NAME_UPDATE_RUNENERGY,
    PKT_NAME_RESET_ANIMS,
    PKT_NAME_UPDATE_PID,
    PKT_NAME_LAST_LOGIN_INFO,
    PKT_NAME_LOGOUT,
    PKT_NAME_P_COUNTDIALOG,
    PKT_NAME_SET_MULTIWAY,
    PKT_NAME_SET_PLAYER_OP,
    /**
     * Turn the minimap off, or to the "hidden but still clickable" middle
     * state (LostCity 274+; one byte, 0/1/2 -- see struct PktMinimapToggle).
     *
     * A name in this list is also what gives the packet a LENGTH in a
     * revision's table: a server packet with no length there consumes zero
     * bytes and misframes everything after it, so a name has to exist here
     * before a decoder does. This one carried its length alone for a while,
     * which is the correct half-measure -- an unhandled packet must still be
     * a correctly skipped one.
     */
    PKT_NAME_MINIMAP_TOGGLE,
    /** Run the current root's CS2 onDialogAbort listeners before teardown. */
    PKT_NAME_TRIGGER_ONDIALOGABORT,
    /** End of a server tick's packet group. The client uses it to know a tick's
     *  worth of state has arrived whole; it carries no payload. Named here
     *  because the mock emits it and a canonical name is what lets the mock's
     *  wire adapter resolve it per revision (108 at 230, 83 at 239). */
    PKT_NAME_SERVER_TICK_END,
    /* RUNCLIENTSCRIPT: run a CS2 clientscript with server-supplied arguments.
     * The world map needs it (the server pushes the player's coord through
     * `worldmap_transmitdata` before opening the interface), and it is the
     * general channel for "server tells the UI something a varp cannot say". */
    PKT_NAME_RUNCLIENTSCRIPT,

    /* maps / vars / audio */
    PKT_NAME_REBUILD_NORMAL,
    /* REBUILD_REGION: the same scene rebuild, but built out of copied zones
     * instead of the map squares under it — the POH, Pest Control, a Barrows
     * tunnel. Its payload shares struct PktMapRebuild with REBUILD_NORMAL and
     * adds the per-zone descriptor grid. */
    PKT_NAME_REBUILD_REGION,
    PKT_NAME_VARP_SMALL,
    PKT_NAME_VARP_LARGE,
    PKT_NAME_VARP_SYNC,  /* restore client copy from server-authoritative set */
    PKT_NAME_VARP_RESET, /* zero both copies (login / cache clear) */
    PKT_NAME_SYNTH_SOUND,
    PKT_NAME_MIDI_SONG,
    PKT_NAME_MIDI_JINGLE,
    /** A track plus a pre-queued tonal variant, swappable without restarting. */
    PKT_NAME_MIDI_SONG_WITHSECONDARY,
    /** Crossfade to that variant, in place. */
    PKT_NAME_MIDI_SWAP,
    /** Stop the current track, with a fade. */
    PKT_NAME_MIDI_SONG_STOP,
    /**
     * Server-driven background ambience: a looping sound that is *not* tied to a
     * loc. Distinct from the loc `ambient_sound_*` fields the scene builder
     * gathers -- an area can have both, and this one has no position at all.
     */
    PKT_NAME_AMBIENTSOUND_START,
    PKT_NAME_AMBIENTSOUND_STOP,

    /* zones + zone sub-packets (sub-packet opcodes share the wire space) */
    PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS,
    PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS,
    PKT_NAME_UPDATE_ZONE_PARTIAL_ENCLOSED,
    PKT_NAME_LOC_MERGE, /* aka P_LOCMERGE */
    PKT_NAME_LOC_ANIM,
    PKT_NAME_OBJ_DEL,
    PKT_NAME_OBJ_REVEAL,
    PKT_NAME_LOC_ADD_CHANGE,
    PKT_NAME_MAP_PROJANIM,
    PKT_NAME_LOC_DEL,
    PKT_NAME_OBJ_COUNT,
    PKT_NAME_MAP_ANIM,
    PKT_NAME_OBJ_ADD,
    /**
     * A sound effect played at a place in the world rather than at the player:
     * a door three squares away, another player's furnace. Carries its own
     * audible radius, and the client discards it outright when the listener is
     * outside that radius rather than attenuating to nothing.
     *
     * Distinct from SYNTH_SOUND, which is the *unpositioned* one the reference
     * queues with a zero location and plays at full volume. Both go through the
     * same effect queue.
     */
    PKT_NAME_SOUND_AREA,
    /**
     * MAP_ANIM addressed to ONE player, as a top-level packet: the tile is a
     * build-area coordinate (zone corner + offset, no zone header) and the
     * plane is the receiving player's own. Played exactly like MAP_ANIM (deob
     * client.java, prot 90 -> new class52 on worldview.field1400).
     */
    PKT_NAME_MAP_ANIM_SPECIFIC,

    /*
     * The origin NPC_INFO's low-resolution deltas are relative to, as a
     * scene-local (build-area) tile pair. Its own packet since revision 222:
     * world entities mean the reference point is no longer always the local
     * player, so the server states it instead of the client assuming it.
     *
     * A revision that has it and is never sent it does not fail -- the client's
     * origin is simply 0,0, and every npc is placed at its raw delta, in the
     * south-west corner of the scene or off it entirely. They decode, they are
     * in the client's npc table with the right ids, and none of them is drawn.
     */
    PKT_NAME_SET_NPC_UPDATE_ORIGIN,

    /**
     * Select the root/dynamic world and plane that the following entity and
     * zone packets address. Revision 239 does not derive the active root plane
     * from PLAYER_INFO: omitting this leaves the actor tracker on the new
     * plane while the rendered WorldView remains on the old one.
     */
    PKT_NAME_SET_ACTIVE_WORLD,

    /**
     * Per-view world-entity (sailing boat) sync: movement ops against the
     * active view's entity list in list order, then a spawn trailer for new
     * entities (rev 239+, WORLDENTITY_INFO_V7). SAILING.md §5.4 — RSProt
     * carries no decoder for the info family, so the layout is transcribed
     * from the deob's Statics.method977.
     */
    PKT_NAME_WORLDENTITY_INFO,

    /**
     * Rebuild the ACTIVE view's deck map (rev 237+, REBUILD_WORLDENTITY_V4):
     * u16 baseX, u16 baseZ (absolute root-world tiles of the view's SW
     * staging corner — deob Statics.method6693 stores them straight into
     * field1405/field1395), then the same source-square count + bit-packed
     * zone-descriptor grid REBUILD_REGION carries, except the grid's
     * dimensions are the active view's spawn-time size and are not on the
     * wire. V3+ dropped V2's leading view-id field: the target is always the
     * SET_ACTIVE_WORLD cursor (deob field5861).
     */
    PKT_NAME_REBUILD_WORLDENTITY,

    /*
     * The social packets the clientscript social commands read (3611-3627,
     * 3800-3890, 3903-3913). Each carries its payload raw (PktRawPayload): the
     * stores that decode them (game/rs_friends_chat, game/rs_clan) need client
     * state the stateless parser does not have -- the VarClanType table, the
     * existing channel a delta applies to.
     */
    PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_FULL,
    PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_SINGLEUSER,
    PKT_NAME_VARCLAN,
    PKT_NAME_VARCLAN_ENABLE,
    PKT_NAME_VARCLAN_DISABLE,
    PKT_NAME_CLANCHANNEL_FULL,
    PKT_NAME_CLANCHANNEL_DELTA,
    PKT_NAME_CLANSETTINGS_FULL,
    PKT_NAME_CLANSETTINGS_DELTA,
    /* g1s clan, gjstr sender, g2 world, g3 counter, g1 chat crown, text. */
    PKT_NAME_MESSAGE_CLANCHANNEL,
    /* g1s clan, g2 world, g3 counter, text. */
    PKT_NAME_MESSAGE_CLANCHANNEL_SYSTEM,
    /* g1 slot, g1s status, g2 obj, g4 price, g4 count, g4 completed count,
     * g4 completed gold; status 0 is an empty slot and the rest is padding. */
    PKT_NAME_UPDATE_STOCKMARKET_SLOT,
    /* The trading-post offer list (struct PktUpdateTradingPost). */
    PKT_NAME_UPDATE_TRADINGPOST,
    /* One boolean each (RSProt HideNpcOps/HideLocOps/HideObjOpsEncoder): while
     * set, that kind's world menu offers only Examine -- no ops, no "Use ...
     * with", no spell target. A cutscene sets all three (RSProx recording 96,
     * the Sleeping Giants foundry reveal). */
    PKT_NAME_HIDENPCOPS,
    PKT_NAME_HIDELOCOPS,
    PKT_NAME_HIDEOBJOPS,

    /* Eased, cycle-timed camera (rev 241 CAM_MOVETO_CYCLES_V3 /
     * CAM_ROTATETO_COORDINATE_V3). Appended so no earlier name renumbers. */
    PKT_NAME_CAM_MOVETO_CYCLES,
    PKT_NAME_CAM_ROTATETO_COORDINATE,

    /* A varp's long value (rev 241 VARP_LONG). Appended likewise. */
    PKT_NAME_VARP_LONG,

    /* A projectile flown by three curve clientscripts (rev 241 zone
     * SCRIPTEDPROJ_ADD, struct PktScriptedProjAdd). Appended likewise. */
    PKT_NAME_SCRIPTEDPROJ_ADD,

    /* The camera's pitch limits widened or put back (CAM_UNLOCK; struct
     * PktCamUnlock). Appended likewise. */
    PKT_NAME_CAM_UNLOCK,

    /* NPC_INFO in extended view (rev 241 NPC_INFO_LARGE_V6): the same stream
     * as PKT_NAME_NPC_INFO, its low-resolution deltas 8 bits wide instead of
     * 6 (struct PktNpcInfo.large). Appended likewise. */
    PKT_NAME_NPC_INFO_LARGE,

    /* What the camera follows (struct PktCamTarget). Appended likewise. */
    PKT_NAME_CAM_TARGET,

    /* The eye eased along an arc (struct PktCamMoveToArc). Appended likewise. */
    PKT_NAME_CAM_MOVETO_ARC,

    /* Appended likewise: the prots a replay used to frame and drop. */
    PKT_NAME_SEND_PING,              /* struct PktSendPing: answered by SEND_PING_REPLY */
    PKT_NAME_UNKNOWN_STRING,         /* struct PktText: kept, as the client keeps it */
    PKT_NAME_REFLECTION_CHECKER,     /* no payload kept: a JVM probe this client cannot run */
    PKT_NAME_LOGOUT_WITHREASON,      /* struct PktLogoutWithReason */
    PKT_NAME_PACKET_GROUP_START,     /* struct PktPacketGroupStart */
    PKT_NAME_SET_INTERACTION_MODE,   /* struct PktInteractionMode */
    PKT_NAME_RESET_INTERACTION_MODE, /* struct PktInteractionMode, modes -1 */
    PKT_NAME_NPC_HEADICON_SPECIFIC,  /* struct PktNpcHeadiconSpecific */
    PKT_NAME_OBJ_ADD_SPECIFIC,       /* struct PktObjSpecific */
    PKT_NAME_OBJ_DEL_SPECIFIC,       /* struct PktObjSpecific */
    PKT_NAME_OBJ_COUNT_SPECIFIC,     /* struct PktObjSpecific */
    PKT_NAME_SITE_SETTINGS,          /* struct PktText */
    PKT_NAME_CLEAR_ENTITIES,         /* no payload */
    PKT_NAME_ZBUF,                   /* struct PktZBuf */
    PKT_NAME_LOGOUT_TRANSFER,        /* struct PktLogoutTransfer */
    PKT_NAME_GROUP_FULL,             /* struct PktRawPayload */

    /* The scripted camera glides back to the follow camera (CAM_SMOOTHRESET;
     * struct PktCamSmoothReset). Appended likewise. */
    PKT_NAME_CAM_SMOOTHRESET,

    /* The per-player forms of the visuals the zone and info packets carry
     * (struct PktAnimSpecific, PktNpcAnimSpecific, PktEntitySpotanimSpecific,
     * PktLocAnimSpecific, PktProjAnimSpecific); the timed camera turns
     * (struct PktCamRotate, PktCamLookAtCycles); the chat lines
     * (struct PktMessagePrivateEcho, PktMessageFriendChannel); URL_OPEN
     * (struct PktText). Appended likewise. */
    PKT_NAME_ANIM_SPECIFIC,
    PKT_NAME_NPC_ANIM_SPECIFIC,
    PKT_NAME_NPC_SPOTANIM_SPECIFIC,
    PKT_NAME_PLAYER_SPOTANIM_SPECIFIC,
    PKT_NAME_LOC_ANIM_SPECIFIC,
    PKT_NAME_PROJANIM_SPECIFIC,
    PKT_NAME_CAM_ROTATEBY,
    PKT_NAME_CAM_ROTATETO,
    PKT_NAME_CAM_LOOKAT_CYCLES,
    PKT_NAME_MESSAGE_PRIVATE_ECHO,
    PKT_NAME_MESSAGE_FRIENDCHANNEL,
    PKT_NAME_URL_OPEN,

    /* Scripted projectile changes, ground item customisation, per-player ops
     * on a ground item (struct PktScriptedProjChange, PktObjCustomise,
     * PktObjUncustomise, PktObjSpecific); which objs the player has unlocked
     * (struct PktObjUnlock); packets the deob reads for no effect or for one
     * value (struct PktText, PktUid192). Appended likewise. */
    PKT_NAME_SCRIPTEDPROJ_CHANGE,
    PKT_NAME_OBJ_CUSTOMISE,
    PKT_NAME_OBJ_UNCUSTOMISE,
    PKT_NAME_OBJ_CUSTOMISE_SPECIFIC,
    PKT_NAME_OBJ_UNCUSTOMISE_SPECIFIC,
    PKT_NAME_OBJ_ENABLED_OPS_SPECIFIC,
    PKT_NAME_OBJUNLOCK_RESET,
    PKT_NAME_OBJUNLOCK_UPDATE,
    PKT_NAME_ACCOUNT_FLAGS,
    PKT_NAME_HISCORE_REPLY,
    PKT_NAME_SET_WEBSITE_TOKEN,
    PKT_NAME_UPDATE_UID192,

    /* One value each (struct PktIntValue); a group's variables
     * (struct PktGroupVar). Appended likewise. */
    PKT_NAME_CAM_MODE,
    PKT_NAME_OCULUS_SYNC,
    PKT_NAME_CAM_SKYBOX,
    PKT_NAME_SET_HEATMAP_ENABLED,
    PKT_NAME_GROUP_VAR,

    /* LostCity 225's map transfer (struct PktMapData): a chunk of a map
     * square's terrain or loc file, and the end of one. The 225 server sends
     * its maps over the game connection, in answer to REBUILD_GETMAPS, and the
     * network hands them to the cache source (ToriRS_Network_SetMapDataSink)
     * rather than to the packet queue, which is waiting on them. */
    PKT_NAME_DATA_LAND,
    PKT_NAME_DATA_LOC,
    PKT_NAME_DATA_LAND_DONE,
    PKT_NAME_DATA_LOC_DONE,

    PKT_NAME_COUNT
};

/* Canonical client -> server packet names (authoritative rev-254 ClientProt
 * set; lc245_2 maps the subset it supports). */
enum GameProtoPktOutName
{
    PKTOUT_NAME_NONE = 0,

    PKTOUT_NAME_NO_TIMEOUT,
    PKTOUT_NAME_IDLE_TIMER,

    PKTOUT_NAME_EVENT_MOUSE_CLICK,
    PKTOUT_NAME_EVENT_MOUSE_MOVE,
    PKTOUT_NAME_EVENT_APPLET_FOCUS,
    PKTOUT_NAME_EVENT_TRACKING,
    PKTOUT_NAME_EVENT_CAMERA_POSITION,

    PKTOUT_NAME_ANTICHEAT_OPLOGIC1,
    PKTOUT_NAME_ANTICHEAT_OPLOGIC2,
    PKTOUT_NAME_ANTICHEAT_OPLOGIC3,
    PKTOUT_NAME_ANTICHEAT_OPLOGIC4,
    PKTOUT_NAME_ANTICHEAT_OPLOGIC5,
    PKTOUT_NAME_ANTICHEAT_OPLOGIC6,
    PKTOUT_NAME_ANTICHEAT_OPLOGIC7,
    PKTOUT_NAME_ANTICHEAT_OPLOGIC8,
    PKTOUT_NAME_ANTICHEAT_OPLOGIC9,
    PKTOUT_NAME_ANTICHEAT_CYCLELOGIC1,
    PKTOUT_NAME_ANTICHEAT_CYCLELOGIC2,
    PKTOUT_NAME_ANTICHEAT_CYCLELOGIC3,
    PKTOUT_NAME_ANTICHEAT_CYCLELOGIC4,
    PKTOUT_NAME_ANTICHEAT_CYCLELOGIC5,
    PKTOUT_NAME_ANTICHEAT_CYCLELOGIC6,
    PKTOUT_NAME_ANTICHEAT_CYCLELOGIC7,

    PKTOUT_NAME_OPOBJ1,
    PKTOUT_NAME_OPOBJ2,
    PKTOUT_NAME_OPOBJ3,
    PKTOUT_NAME_OPOBJ4,
    PKTOUT_NAME_OPOBJ5,
    PKTOUT_NAME_OPOBJT,
    PKTOUT_NAME_OPOBJU,

    PKTOUT_NAME_OPNPC1,
    PKTOUT_NAME_OPNPC2,
    PKTOUT_NAME_OPNPC3,
    PKTOUT_NAME_OPNPC4,
    PKTOUT_NAME_OPNPC5,
    PKTOUT_NAME_OPNPCT,
    PKTOUT_NAME_OPNPCU,

    PKTOUT_NAME_OPLOC1,
    PKTOUT_NAME_OPLOC2,
    PKTOUT_NAME_OPLOC3,
    PKTOUT_NAME_OPLOC4,
    PKTOUT_NAME_OPLOC5,
    PKTOUT_NAME_OPLOCT,
    PKTOUT_NAME_OPLOCU,

    PKTOUT_NAME_OPPLAYER1,
    PKTOUT_NAME_OPPLAYER2,
    PKTOUT_NAME_OPPLAYER3,
    PKTOUT_NAME_OPPLAYER4,
    PKTOUT_NAME_OPPLAYER5,
    PKTOUT_NAME_OPPLAYERT,
    PKTOUT_NAME_OPPLAYERU,

    PKTOUT_NAME_OPHELD1,
    PKTOUT_NAME_OPHELD2,
    PKTOUT_NAME_OPHELD3,
    PKTOUT_NAME_OPHELD4,
    PKTOUT_NAME_OPHELD5,
    PKTOUT_NAME_OPHELDT,
    PKTOUT_NAME_OPHELDU,

    PKTOUT_NAME_INV_BUTTON1,
    PKTOUT_NAME_INV_BUTTON2,
    PKTOUT_NAME_INV_BUTTON3,
    PKTOUT_NAME_INV_BUTTON4,
    PKTOUT_NAME_INV_BUTTON5,
    PKTOUT_NAME_INV_BUTTOND,

    PKTOUT_NAME_IF_BUTTON,
    /* IF_BUTTON1..10 (RSProt If3Button): op N of an IF3 component, carrying the
     * packed component uid plus the sub id (a grid cell index, or -1 for a
     * plain widget). IF_BUTTON above is the op-less plain click; these are the
     * numbered verbs `if_setop` installs — the world map orb's "World Map" is
     * op 2 on component 160:53. */
    PKTOUT_NAME_IF_BUTTON1,
    PKTOUT_NAME_IF_BUTTON2,
    PKTOUT_NAME_IF_BUTTON3,
    PKTOUT_NAME_IF_BUTTON4,
    PKTOUT_NAME_IF_BUTTON5,
    PKTOUT_NAME_IF_BUTTON6,
    PKTOUT_NAME_IF_BUTTON7,
    PKTOUT_NAME_IF_BUTTON8,
    PKTOUT_NAME_IF_BUTTON9,
    PKTOUT_NAME_IF_BUTTON10,
    /*
     * IF_BUTTONX / IF_SUBOP — the one packet the whole family above collapses
     * into from revision ~237.
     *
     * `p4 combinedId, p2 sub, p2 obj, p1 op` (IF_SUBOP adds `p1 subop`), and
     * the OP NUMBER IS A FIELD rather than the opcode. That is why the newer
     * table has no OPHELD1..5, no INV_BUTTON1..5 and no IF_BUTTON1..10: twenty-
     * two opcodes became two, and `obj` (0xffff for "not an item") is what
     * separates an inventory verb from a plain widget click.
     *
     * The server already reads them (`osrs239_inbound.c` fans them back out to
     * the canonical names); these exist so the *client* can name them, because
     * `net_out_opcode` refuses a canonical name the revision's table does not
     * carry — and refusing is silent. With no row, every equip, every use-on
     * and every tab click at 239 was built, encrypted, and dropped before it
     * reached the socket.
     */
    PKTOUT_NAME_IF_BUTTONX,
    PKTOUT_NAME_IF_SUBOP,
    /* IF_TRIGGEROPLOCAL (CS2 2929). Unlike IF_BUTTONX, its typed tail has no
     * on-wire type tags: crc selects the server-side signature. */
    PKTOUT_NAME_IF_SCRIPT_TRIGGER,
    /* IF_BUTTONT: the use-on, component to component — 230's OPHELDU and
     * OPHELDT in one packet, with the target and the selected item
     * interleaved rather than written as two triples. */
    PKTOUT_NAME_IF_BUTTONT,
    /* CLICK_WORLD_MAP: a click on the open world map surface, as the absolute
     * tile it landed on (packed level<<28 | x<<14 | z). */
    PKTOUT_NAME_CLICK_WORLD_MAP,
    PKTOUT_NAME_RESUME_PAUSEBUTTON,
    PKTOUT_NAME_CLOSE_MODAL,
    PKTOUT_NAME_RESUME_P_COUNTDIALOG,
    PKTOUT_NAME_RESUME_P_NAMEDIALOG,
    PKTOUT_NAME_RESUME_P_STRINGDIALOG,
    PKTOUT_NAME_RESUME_P_COUNTDIALOG_LONG,
    PKTOUT_NAME_RESUME_P_OBJDIALOG,
    PKTOUT_NAME_TUT_CLICKSIDE,

    PKTOUT_NAME_MAP_BUILD_COMPLETE,
    PKTOUT_NAME_MOVE_OPCLICK,
    PKTOUT_NAME_REPORT_ABUSE,
    PKTOUT_NAME_MOVE_MINIMAPCLICK,
    PKTOUT_NAME_MOVE_GAMECLICK,
    /** Sailing's 16-point compass bearing; revision 239 carries one raw byte. */
    PKTOUT_NAME_SET_HEADING,

    PKTOUT_NAME_IGNORELIST_DEL,
    PKTOUT_NAME_IGNORELIST_ADD,
    PKTOUT_NAME_FRIENDLIST_DEL,
    PKTOUT_NAME_FRIENDLIST_ADD,
    PKTOUT_NAME_IDK_SAVEDESIGN,
    PKTOUT_NAME_CHAT_SETMODE,
    PKTOUT_NAME_MESSAGE_PRIVATE,
    PKTOUT_NAME_MESSAGE_PUBLIC,
    PKTOUT_NAME_CLIENT_CHEAT,

    /** Client reports Display layout mode + canvas size (mock-local opcode;
     *  RSProt WINDOW_STATUS is op 10, but that collides with OPNPC2 here).
     *  mode is OpenRune clientMode 0/1/2, not just fixed/resizable. */
    PKTOUT_NAME_WINDOW_STATUS,

    /* Clientscript-command packets: bug_report (3116), chat_sendabusereport
     * (5002, SEND_SNAPSHOT at rev 239), opplayer ops 6..8 (3107), and the
     * friends-chat and clan requests (36xx / 38xx). */
    PKTOUT_NAME_BUG_REPORT,
    PKTOUT_NAME_SEND_SNAPSHOT,
    PKTOUT_NAME_OPPLAYER6,
    PKTOUT_NAME_OPPLAYER7,
    PKTOUT_NAME_OPPLAYER8,
    PKTOUT_NAME_FRIENDCHAT_KICK,
    PKTOUT_NAME_FRIENDCHAT_SETRANK,
    PKTOUT_NAME_FRIENDCHAT_JOIN_LEAVE,
    PKTOUT_NAME_CLANCHANNEL_FULL_REQUEST,
    PKTOUT_NAME_CLANSETTINGS_FULL_REQUEST,
    PKTOUT_NAME_CLANCHANNEL_KICKUSER,
    PKTOUT_NAME_AFFINEDCLANSETTINGS_ADDBANNED_FROMCHANNEL,
    PKTOUT_NAME_AFFINEDCLANSETTINGS_SETMUTED_FROMCHANNEL,

    /* The answer to SEND_PING: its two values back, with the frame rate. */
    PKTOUT_NAME_SEND_PING_REPLY,

    /* Leaving the free camera (deob Statics.method6646). Appended likewise. */
    PKTOUT_NAME_EXIT_FREECAM,

    /* Examine: an npc's or a loc's text is the SERVER's (RSProx index 4563
     * [1374]: OPNPC6 -> MESSAGE_GAME type 28 npc_examine; OPLOC6_V2 -> 29
     * loc_examine). An obj states its own in the cache. Appended so no
     * existing name moves. */
    PKTOUT_NAME_OPNPC6,
    PKTOUT_NAME_OPLOC6,
    PKTOUT_NAME_OPOBJ6,

    /* A world entity's (a boat hull's) ops 1..5 by its index, and 6 its
     * examine by type (RSProx index 4128 [~1130], rev 238: `opworldentity2
     * worldentity=(index=1503 ...)` -> the hull's op; `opworldentity6
     * worldentity=13` -> MESSAGE_GAME 47 worldentity_examine). Contiguous:
     * OPWORLDENTITY1 + (op - 1). */
    PKTOUT_NAME_OPWORLDENTITY1,
    PKTOUT_NAME_OPWORLDENTITY2,
    PKTOUT_NAME_OPWORLDENTITY3,
    PKTOUT_NAME_OPWORLDENTITY4,
    PKTOUT_NAME_OPWORLDENTITY5,
    PKTOUT_NAME_OPWORLDENTITY6,

    /* LostCity 225: the map files a REBUILD_NORMAL named that the client
     * lacks, each a kind (0 terrain, 1 locs) and a square. */
    PKTOUT_NAME_REBUILD_GETMAPS,

    PKTOUT_NAME_COUNT
};

#endif
