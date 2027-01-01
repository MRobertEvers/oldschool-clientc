#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_WIRE_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_WIRE_H

/*
 * The outbound wire adapter: which revision's bytes this server writes.
 *
 * This is the fourth vtable seam in the net stack and it is deliberately shaped
 * like the other three -- `ToriRSServerTransport` (where the bytes go),
 * `NetLoginVTable` (how the handshake runs), `GameProtoRevTable` (what the
 * client reads). Same contract in all four: a struct of function pointers, one
 * instance per implementation, a `_by_name` resolver, and NULL slots meaning
 * "the classic behaviour". Nothing above the seam asks which revision it is.
 *
 * ## Why this could not stay an enum
 *
 * `torirs_server_encode.c` used to hold its 50 opcodes in a file-local `enum` of
 * literals. That was honest while there was one revision, and it hid three
 * things the moment there were two:
 *
 *  1. **Opcodes move.** IF_OPENTOP is 60 at revision 230 and 96 at 239.
 *  2. **Opcodes disappear.** There is no UPDATE_PID and no P_COUNTDIALOG at
 *     239 -- the local player's index rides in the login response and the count
 *     dialog is a clientscript. A literal cannot express "absent", so an enum
 *     forces every revision to have every packet.
 *  3. **Payloads move even when the size does not.** This is the one that costs
 *     debugging days. IF_OPENTOP is a 2-byte interface id at both revisions and
 *     is written `p2Alt1` at 230, `p2Alt2` at 239. IF_OPENSUB is 7 bytes at
 *     both and writes its three fields in the opposite ORDER. A packet like
 *     that frames perfectly, passes every length assert, and arrives as a
 *     different interface.
 *
 * Point 3 is why `payload` is not a sparse list of overrides over a shared
 * default. A revision's writer set is *whole*: if `payload` is non-NULL, every
 * packet it does not name is REFUSED rather than written with the other
 * revision's layout. Refusing is visible; a wrong layout is not. This is the
 * same choice `osrs239_parse.c` makes on the way in.
 *
 * ## What "the 230 payloads" actually are
 *
 * Not RSProt's. `src/net/rev/osrs230/` is a hybrid: about a third of its
 * opcodes were assigned by this project and its payloads are lc254-shaped,
 * because it is paired with this repo's own client and the two only have to
 * agree with each other. So the 230 wire adapter's `payload` is NULL, meaning
 * "whatever torirs_server_encode.c has always written", and that is correct for the
 * only client it talks to. The 239 adapter's payloads are transcribed from
 * RSProt because its client is not ours.
 */

#include "net/rev/pktnames.h"

#include <stdint.h>

struct RsprotBuf;
struct ToriRSServerZoneEvent;
struct RsprotPlayerInfoWriter;
struct RsprotPlayerUpdate;

/* ------------------------------------------------------------------ */
/* Payload writers                                                     */
/* ------------------------------------------------------------------ */

/*
 * A payload writer receives an opened buffer and the packet's fields, and
 * writes the body only -- no opcode, no length. Framing is the adapter's job.
 *
 * The argument lists are the union of what the revisions need, which is why
 * some carry a field a given revision ignores (239's REBUILD_NORMAL has no
 * XTEA keys, but 230's does). A writer that ignores an argument is stating
 * that its revision does not carry it; a writer that is absent is stating that
 * nobody has transcribed it yet.
 */
struct ToriRSServerWirePayload
{
    void (*if_opentop)(struct RsprotBuf* buf, int interface_id);
    void (*if_opensub)(struct RsprotBuf* buf, int interface_id, int dest_uid, int type);
    void (*if_closesub)(struct RsprotBuf* buf, int dest_uid);
    void (*if_movesub)(struct RsprotBuf* buf, int source_uid, int dest_uid);
    void (*if_setevents)(
        struct RsprotBuf* buf,
        int component_uid,
        int start,
        int end,
        uint32_t events1,
        uint32_t events2);
    void (*if_setcolour)(struct RsprotBuf* buf, int component_uid, int colour);
    void (*if_sethide)(struct RsprotBuf* buf, int component_uid, int hide);
    void (*if_setmodel)(struct RsprotBuf* buf, int component_uid, int model_id);
    void (*if_setobject)(struct RsprotBuf* buf, int component_uid, int obj_id, int value);
    void (*if_setposition)(struct RsprotBuf* buf, int component_uid, int x, int y);
    void (*if_setscroll)(struct RsprotBuf* buf, int component_uid, int position);
    void (*if_setrotatespeed)(
        struct RsprotBuf* buf,
        int component_uid,
        int x_speed,
        int y_speed);
    void (*if_setangle)(
        struct RsprotBuf* buf,
        int component_uid,
        int zoom,
        int angle_x,
        int angle_y);
    void (*if_setnpchead_active)(struct RsprotBuf* buf, int component_uid, int index);
    void (*if_setplayermodel_basecolour)(
        struct RsprotBuf* buf,
        int component_uid,
        int index,
        int colour);
    void (*if_setplayermodel_bodytype)(
        struct RsprotBuf* buf,
        int component_uid,
        int body_type);
    void (*if_setplayermodel_obj)(
        struct RsprotBuf* buf,
        int component_uid,
        int obj_id);
    void (*if_setplayermodel_self)(
        struct RsprotBuf* buf,
        int component_uid,
        int copy_objs);
    void (*varp_small)(struct RsprotBuf* buf, int varp, int value);
    void (*varp_large)(struct RsprotBuf* buf, int varp, int value);
    void (*update_runenergy)(struct RsprotBuf* buf, int hundredths);
    void (*update_runweight)(struct RsprotBuf* buf, int kilograms);
    void (*update_stat)(
        struct RsprotBuf* buf,
        int stat,
        int level,
        int xp,
        int boosted);
    void (*cam_moveto)(
        struct RsprotBuf* buf,
        int x,
        int z,
        int height,
        int rate,
        int rate2);
    void (*cam_lookat)(
        struct RsprotBuf* buf,
        int x,
        int z,
        int height,
        int rate,
        int rate2);
    /* CAM_MOVETO_CYCLES / CAM_ROTATETO_COORDINATE (241): absolute world tiles.
     * NULL at a revision the server does not send them at. */
    void (*cam_moveto_cycles)(
        struct RsprotBuf* buf,
        int x,
        int z,
        int height,
        int cycles,
        int ignore_terrain,
        int easing);
    void (*cam_rotateto_coordinate)(
        struct RsprotBuf* buf,
        int x,
        int z,
        int height,
        int cycles,
        int easing);
    void (*cam_shake)(
        struct RsprotBuf* buf,
        int axis,
        int random,
        int amplitude,
        int rate);
    /** CAM_UNLOCK's one byte (0 or 1), in the revision's byte transform. */
    void (*cam_unlock)(
        struct RsprotBuf* buf,
        int unlock);
    /**
     * One zone sub-packet's payload, by canonical name.
     *
     * A single slot rather than one per event because they share a shape --
     * a packed coord-in-zone byte, a packed loc-properties byte, an id -- and
     * differ only in field order and byte order. Returns 1 when it wrote the
     * event, 0 when this revision has no writer for that kind, which the caller
     * turns into a dropped sub-packet rather than a mis-encoded one.
     *
     * `props` is (shape << 2) | angle and `pos` is (x << 4) | z within the
     * zone; both are already packed by the caller, identically at both
     * revisions.
     */
    int (*zone_payload)(
        struct RsprotBuf* buf,
        int pkt_name,
        const struct ToriRSServerZoneEvent* event,
        int pos,
        int props);

    /**
     * A zone header: which zone the sub-packets that follow apply to.
     *
     * Three bytes at revision 239 against the hybrid's two — the level is a
     * field the 230 table has no room for, so a 239 client reading our old
     * header takes the first sub-packet's opcode as the level and everything
     * after it is one byte out.
     */
    void (*zone_header)(struct RsprotBuf* buf, int pkt_name, int zone_x, int zone_z,
                        int level);

    /** `name` is the sender, or NULL for a line nobody sent. */
    void (*message_game)(struct RsprotBuf* buf, int type, const char* name, const char* text);
    void (*if_settext)(struct RsprotBuf* buf, int uid, const char* text);
    void (*if_setnpchead)(struct RsprotBuf* buf, int uid, int npc_id);
    void (*if_setanim)(struct RsprotBuf* buf, int uid, int anim_id);
    void (*if_setplayerhead)(struct RsprotBuf* buf, int uid);
    void (*set_map_flag)(struct RsprotBuf* buf, int level, int x, int z);
    /* The flag cleared. At 236+ (SET_MAP_FLAG_V2, an absolute packed coord)
     * Jagex clears with CoordGrid.INVALID, the packed -1: RSProx prints it
     * `coord=null` (index 4378 [92]). Coord 0 is a tile, not a clear. */
    void (*unset_map_flag)(struct RsprotBuf* buf);
    void (*chat_filter)(struct RsprotBuf* buf, int public_, int private_, int trade);
    void (*synth_sound)(struct RsprotBuf* buf, int id, int loops, int delay);
    void (*midi_song)(
        struct RsprotBuf* buf,
        int id,
        int fade_out_delay,
        int fade_out_speed,
        int fade_in_delay,
        int fade_in_speed);
    /** MidiSongStopEncoder v12: p2Alt3 delay, p2Alt3 speed. Silence, as a
     *  packet of its own — MIDI_SONG cannot express it, because every id it can
     *  carry is a track. */
    void (*midi_song_stop)(
        struct RsprotBuf* buf,
        int fade_out_delay,
        int fade_out_speed);
    /** MIDI_SONG with a second arrangement held for a later MIDI_SWAP: the
     *  music table's `secondary_track` (RSProx index 4408 [318]: 774 over
     *  810). NULL on a revision with no writer; MIDI_SONG is sent instead. */
    void (*midi_song_withsecondary)(
        struct RsprotBuf* buf,
        int primary_id,
        int secondary_id,
        int fade_out_delay,
        int fade_out_speed,
        int fade_in_delay,
        int fade_in_speed);
    /** MidiJingleEncoder v16 (revs 239): p3 length_in_millis, p2Alt3 id.
     *  Confirmed against the vendored rsprot codec, the 239 Kotlin
     *  transcription, and the rev-239 deob -- see torirs_server_wire.c. */
    void (*midi_jingle)(struct RsprotBuf* buf, int id, int length_ms);
    /** UPDATE_STOCKMARKET_SLOT (rev 241: the 34-byte "version 2" form, RSProx
     *  index 4426 [97..106]): one Grand Exchange offer slot, whole. `status` 0
     *  is the empty slot. NULL where a revision has no such packet. */
    /** VARP_LONG (rev 241): a client varp holding a long (the Grand Exchange's
     *  ge_newoffer_price, RSProx index 4426 [82..106]). NULL where absent. */
    void (*varp_long)(struct RsprotBuf* buf, int id, int64_t value);
    void (*update_stockmarket_slot)(
        struct RsprotBuf* buf,
        int slot,
        int status,
        int obj,
        int64_t price,
        int count,
        int completed_count,
        int64_t completed_gold);
    /** AmbientSoundStartEncoder v2: p1Add fade flag, p2 soundscape id. The id
     *  is a config-group-15 record, not a sound effect. */
    void (*ambientsound_start)(struct RsprotBuf* buf, int id, int fade);
    void (*ambientsound_stop)(struct RsprotBuf* buf, int fade);
    void (*friendlist_loaded)(struct RsprotBuf* buf, int status);
    /**
     * MESSAGE_PRIVATE. RSProt's MessagePrivate (223-241) names the sender by
     * display name and splits the message's identity into the sender's world
     * and a 24-bit per-world counter; the 2004 form is p8 name37 + p4 id. The
     * text is OldSchool's Huffman either way (net/chat_huffman.h).
     */
    void (*message_private)(struct RsprotBuf* buf, const char* from, int world, int counter,
                            int crown, uint8_t const* text, int text_len);
    /** One UPDATE_FRIENDLIST row. Rev 239 is a name/string record rather than
     *  the classic p8 base37 + p1 world tuple: the display name, the previous
     *  display name ("" for none), and `match_previous`, the leading byte the
     *  client reads as "find the row by the previous name too" (a rename;
     *  Statics.method10091 var4); `rank` is the friend's friends-chat rank
     *  (RSProt's `friend.rank`, the byte after the world). */
    void (*friend_entry)(struct RsprotBuf* buf, const char* name, const char* previous,
                         int match_previous, int world, int rank);
    /**
     * UPDATE_FRIENDCHAT_CHANNEL_FULL_V2's body for a channel (the empty body,
     * "no channel", is the caller's: it writes nothing). RSProt states one
     * layout for 222..242: jstr owner, p8 channel name37, p1 kick rank, the
     * member count as a smart (null) byte, then jstr name, p2 world, p1 rank,
     * jstr world name per member. NULL on a revision with no friends chat.
     */
    void (*friendchat_full)(struct RsprotBuf* buf, const char* owner, int64_t channel37,
                            int kick_rank, const char* const* names, const int* worlds,
                            const int* ranks, int count);
    /** UPDATE_FRIENDCHAT_CHANNEL_SINGLEUSER: jstr name, p2 world, p1 rank,
     *  and the world name unless rank is -128 (the delete). */
    void (*friendchat_user)(struct RsprotBuf* buf, const char* name, int world, int rank);
    /** MESSAGE_FRIENDCHANNEL: jstr sender, p8 channel name37, p2 world, p3
     *  the per-world message counter, p1 crown, then the Huffman text. */
    void (*message_friendchannel)(struct RsprotBuf* buf, const char* sender, int64_t channel37,
                                  int world, int counter, int crown, uint8_t const* text,
                                  int text_len);
    /** The header of an inventory update; the slot loop follows in the caller,
     *  which is the only thing that knows the container. */
    void (*inv_header)(struct RsprotBuf* buf, int pkt_name, int uid, int container,
                       int capacity);
    /** One inventory slot. `slot` is ignored by the FULL form, which is
     *  positional, and leads the PARTIAL form. */
    void (*inv_slot)(struct RsprotBuf* buf, int pkt_name, int slot, int obj_id,
                     int count);
    /** UPDATE_INV_FULL whole: `slot_count` slots, obj_ids[i] -1 for an empty
     *  one. A wire that has it is used instead of inv_header + inv_slot (the
     *  OSRS wires from 241 on, through RSProt's codec). */
    void (*inv_full)(struct RsprotBuf* buf, int uid, int container, int const* obj_ids,
                     int const* counts, int slot_count);
    /** UPDATE_INV_PARTIAL whole: `changed` slots, slot_ids[i] each one's slot. */
    void (*inv_partial)(struct RsprotBuf* buf, int uid, int container, int const* slot_ids,
                        int const* obj_ids, int const* counts, int changed);
    /** IF_CLEARINV, SET_PLAYER_OP and MAP_ANIM_SPECIFIC, where the wire writes
     *  them (the OSRS wires from 241 on); NULL: the encoder's own layout. */
    void (*if_clearinv)(struct RsprotBuf* buf, int component_uid);
    void (*set_player_op)(struct RsprotBuf* buf, int slot, int primary, const char* text);
    void (*map_anim_specific)(struct RsprotBuf* buf, int id, int height, int delay,
                              int coord_packed);
    /** Stop one inventory transmit. Rev 230 addresses the component; rev 239
     *  removes the client-side container by inventory id. */
    void (*inv_stop_transmit)(struct RsprotBuf* buf, int component_uid, int inv_id);

    /**
     * RUNCLIENTSCRIPT's argument block.
     *
     * The type string is NUL-terminated at this revision rather than
     * newline-terminated, and the script id is a plain p4 after the arguments
     * (which are still written in reverse). `types` is one char per argument.
     */
    void (*run_clientscript)(
        struct RsprotBuf* buf,
        int script_id,
        const char* types,
        int const* intv,
        const char* const* strv,
        int argc);

    /** One ignore-list entry. The list is name-based at this revision rather
     *  than a flat array of base-37 longs: the display name and the previous
     *  display name ("" for none). */
    void (*ignore_entry)(struct RsprotBuf* buf, const char* name, const char* previous);

    /** The whole REBUILD_REGION: header, the distinct source-square count and
     *  the descriptor grid. `zones` is level-major, then x, then z, with -1
     *  where the window has no zone (TORIRSSERVER_MAPINSTANCE_* dimensions).
     *  `keys` is each distinct square's loc key (distinct_squares * 4 words,
     *  torirs_server_mapkeys.h), for a layout with a key block; the V2 layouts
     *  (237 on) have none and ignore it. */
    void (*rebuild_region)(
        struct RsprotBuf* buf,
        int zone_x,
        int zone_z,
        int reload,
        int32_t const* zones,
        int distinct_squares,
        int32_t const* keys);

    /**
     * REBUILD_WORLDENTITY_V4's header (op 109, revision 237+): the SW tile of
     * the view being rebuilt, then the distinct source-square count. The zone
     * descriptor grid follows and is bit-packed by the caller, exactly as for
     * REBUILD_REGION — and unlike the classic packet there is no XTEA key
     * block at all (map archives are stored plain from 237).
     *
     * The packet carries no view id: the view is whichever SET_ACTIVE_WORLD
     * last selected, which is why the encoder sends this inside a sandwich.
     */
    void (*rebuild_worldentity)(
        struct RsprotBuf* buf,
        int base_x,
        int base_z,
        int source_squares);

    /**
     * WORLDENTITY_INFO_V7's spawn-trailer scalars (op 122), the three that use
     * RS alt transforms: the size nibble byte through `(-b) & 0xFF`, the
     * priority group through `(b - 128) & 0xFF`, and the config id as a SIGNED
     * little-endian u16. Split out from the rest of the record because these
     * three are the whole per-revision claim — the id, the flag byte and the
     * transform bitfield are plain.
     */
    void (*wev_spawn_scalars)(
        struct RsprotBuf* buf,
        int size_byte,
        int priority_group,
        int config_id);

    /** WORLDENTITY_INFO_V7's updateFlags payload: the 5-bit op mask through
     *  `(128 - b) & 0xFF`. Only written when flag bit 0x2 is set. */
    void (*wev_op_mask)(struct RsprotBuf* buf, int op_mask);

    /*
     * Revision 241 reordered the world-entity spawn head and the flag
     * payload (RSProx WorldEntityInfoClient, osrs-241). NULL means the 239
     * shape: the encoder writes the flags byte plain and calls
     * `wev_spawn_scalars`, and the sequence block is `p2 id, p1 delay`.
     *
     * `wev_spawn_header` writes everything after the 2-byte view id up to
     * the transform -- flags, size, priority, config, in its revision's order.
     * `wev_seq` writes the 0x1 sequence block of an update record.
     */
    void (*wev_spawn_header)(
        struct RsprotBuf* buf,
        int flags,
        int size_byte,
        int priority_group,
        int config_id);
    void (*wev_seq)(struct RsprotBuf* buf, int seq_id, int delay);
    /* The update-flag bits of the sequence block and the op mask. 242 swapped
     * them (sequence 0x2, ops 0x1); 0 means every earlier revision's 0x1 and
     * 0x2. Read through ToriRSServer_WireWevSeqFlag / ToriRSServer_WireWevOpsFlag. */
    int wev_seq_flag;
    int wev_ops_flag;
    /** REBUILD_NORMAL after any login block: `keys` is each square's loc key
     *  (key_squares * 4 words, x-major, torirs_server_mapkeys.h), for a layout
     *  with a key block; the V2 layouts (237 on) have none and ignore it. */
    void (*rebuild_normal)(
        struct RsprotBuf* buf,
        int world_area,
        int zone_x,
        int zone_z,
        const int32_t* keys,
        int key_squares);
    /**
     * REBUILD_NORMAL at a revision whose rebuild also PLACES the local player
     * (osrs1: the player's scene-local tile leads the key block and the level
     * trails it, Client.java rebuildPacket -> startRebuild; there is no GPI
     * init block). Used instead of `rebuild_normal` when set.
     */
    void (*rebuild_normal_placed)(
        struct RsprotBuf* buf,
        int local_x,
        int local_z,
        int level,
        int zone_x,
        int zone_z,
        const int32_t* keys,
        int key_squares);
    /**
     * PLAYER_INFO, whole: the GPI bit sections every OSRS revision shares
     * (3rd/rsprot/streams/player_info_write.c) and then this revision's extended-info
     * tail (wire/osrs<N>/osrs<N>_player_info.c). One slot rather than a field
     * list because the stream is a codec, not a list of fields.
     */
    void (*player_info)(
        struct RsprotBuf* buf,
        struct RsprotPlayerInfoWriter* state,
        const struct RsprotPlayerUpdate* updates,
        int count);
};

/* ------------------------------------------------------------------ */
/* The adapter                                                         */
/* ------------------------------------------------------------------ */

/** Where a wire tells the client its own player index. 0 is not a value: a
 *  wire states it (wire_checked). */
enum ToriRSServerWirePid
{
    WIRE_PID_UNSTATED = 0,
    /** In an UPDATE_PID packet sent at login (osrs230's {p2 index, p1 members}). */
    WIRE_PID_PACKET = 1,
    /** In the login reply (osrs1's slot; 239+'s LoginResponse.Ok index): the
     *  revision has no UPDATE_PID, and ToriRSServer_SendUpdatePid sends
     *  nothing, carried rather than dropped. */
    WIRE_PID_LOGIN_REPLY = 2,
};

struct ToriRSServerWire
{
    char const* name;
    int revision;
    /** RSProt's id for the revision this wire speaks (RsprotRev.id): its codec
     *  rows, prot table and info-stream layouts. osrs243's derived revisions
     *  (wide ids, docs/PACK_REVCONFIG.md) share `revision` 243 and differ
     *  here. 0 for the wires that write by hand (230, 239, osrs1). */
    uint32_t rsprot_rev;
    /** The PLAYER_INFO appearance block's shape (enum AppearanceEncoding,
     *  pkt_player_appearance.h) where the wire writes the 239+ block:
     *  APPEARANCE_ENC_V5, or osrs243's derived revisions' wide encodings.
     *  Unused by the wires that write the classic block (230, osrs1). */
    int appearance;
    /** The wide-id set this wire's revision carries (RSCACHE_WIDE_*): 0 for
     *  every base revision, the set for osrs243's derived revisions
     *  (osrs243.<set>, docs/PACK_REVCONFIG.md). */
    uint32_t wide_ids;
    /** The highest npc type this wire can name: NPC_INFO's TRANSFORMATION
     *  is two bytes with 0xffff meaning "none" (TORIRSSERVER_NPC_CONFIG_MAX),
     *  and four in osrs243's derived revisions with wide npc ids. */
    int npc_type_max;
    /** Where the client learns its own index (enum ToriRSServerWirePid). */
    int local_pid;
    /** REBUILD_NORMAL's xtea keys leave out the squares the revision-1 client
     *  leaves out of its key walk around Tutorial Island (Client.rebuildPacket:
     *  with the build centre in square 48|49,48 or 48,148, z 49, 149, 147,
     *  x 50 and 49,47). 1 on the osrs1 wire, 0 (unstated) on every other. The
     *  client's side is its revconfig's `[features]
     *  rebuild_keys_skip_tutorial_squares`; the two must agree. */
    int rebuild_keys_skip_tutorial_squares;

    /** Canonical PKT_NAME_* -> wire opcode. **-1 means the revision has no
     *  such packet**, which is a real answer and not an error: the caller
     *  drops it (loudly, once) instead of writing a negative opcode. */
    int (*opcode)(int pkt_name);

    /** Wire opcode -> framing size: >=0 fixed, -1 var-u8, -2 var-u16. Used by
     *  the length check that catches an encoder disagreeing with its table. */
    int (*payload_size)(int wire_opcode);

    /** Wire opcode -> the revision's own name for it, for logs. A trace can
     *  then be grepped straight back into RSProt. NULL-safe. */
    char const* (*prot_name)(int wire_opcode);

    /**
     * The byte that identifies a sub-packet INSIDE
     * UPDATE_ZONE_PARTIAL_ENCLOSED. -1 when the revision cannot carry it there.
     *
     * This is a separate question from `opcode` and the two revisions answer it
     * differently, which is exactly why it is a slot rather than a reuse:
     *
     *   230  the same top-level opcode. A zone sub-packet is looked up in the
     *        same table as a normal packet, which is why this repo's 230 table
     *        had to pick sub-packet numbers that collide with nothing.
     *   239  the ORDINAL of RSProt's IndexedZoneProtEncoder enum -- neither the
     *        top-level opcode nor RSProt's own OldSchoolZoneProt id, both of
     *        which are different numbers that would decode as a different
     *        sub-packet. See RSPROT_OSRS239_ZONE_* in 3rd/rsprot/gen/osrs239_prot.h.
     *
     * Getting this wrong is invisible at the frame level: the enclosed blob is
     * length-prefixed as a whole, so a wrong sub-code produces a well-formed
     * packet whose contents are read as some other event.
     */
    int (*zone_sub_code)(int pkt_name);

    /*
     * The INBOUND table: what the client sends us.
     *
     * Separate slots because it is a separate table with its own numbering —
     * MOVE_GAMECLICK is opcode 86 at revision 230 and 114 at 239 — and because
     * forgetting it is a silent, total failure rather than a partial one. The
     * outbound path was made revision-driven first and this was left reading
     * the 230 table; every packet a 239 client sent was then framed with the
     * wrong length, so the inbound stream desynchronised on the client's first
     * word and the server misread everything after it. Nothing logs an error:
     * unknown opcodes frame as zero-length by design.
     */
    /** Wire opcode -> payload size: >=0 fixed, -1 var-u8, -2 var-u16. */
    int (*packetout_size)(int wire_opcode);
    /** Wire opcode -> canonical PKTOUT_NAME_*, or PKTOUT_NAME_NONE. */
    int (*packetout_name)(int wire_opcode);

    /** Wire opcode -> the revision's own INBOUND name, for logs. A separate
     *  slot from `prot_name` because the two directions are separate tables
     *  with separate numbering: opcode 114 is MOVE_GAMECLICK arriving and
     *  RUNCLIENTSCRIPT leaving, so naming one with the other's table produces
     *  a trace that is not merely unhelpful but actively misleading. */
    char const* (*packetout_prot_name)(int wire_opcode);

    /**
     * Rewrite an inbound body into the one `torirs_server_world.c` reads, or NULL
     * when the revision's client already sends it.
     *
     * A THIRD slot rather than a smarter `packetout_name`, because inbound the
     * client writes the bytes and we do not get to choose them. Two things a
     * name lookup cannot express turn up at 239:
     *
     *  - the fields inside a packet moved. `OPLOC1_V2` is
     *    `z, x, ctrl, subop, id` where the 230 body is `x, z, id`: the same
     *    length, the same opcode after the table maps it, and not one field in
     *    the same place. The packet frames, so the stream never desynchronises
     *    and nothing is logged; the interaction just names a loc that is not
     *    there;
     *
     *  - a family collapsed into one opcode. IF_BUTTON1..10, OPHELD1..5 and
     *    INV_BUTTON1..5 are all `IF_BUTTONX` at 239 with the op number in the
     *    payload, so ONE wire opcode has to resolve to one of twenty canonical
     *    names -- which is why this returns a name and not a length.
     *
     * Every wire has one (ToriRSServer_WireAt checks): 230's client writes
     * the bodies the handlers read before their ids became four bytes, and
     * its translate is that revision's form.
     */
    int (*translate_in)(
        int wire_opcode,
        int name,
        uint8_t const* in,
        int in_len,
        uint8_t* out,
        int out_cap,
        int* out_len);

    /**
     * 1 = opcodes >= 0x80 are written as TWO stream-cipher bytes
     * (`(op >> 8) | 0x80`, then `op & 0xFF`) -- RSProt's pSmart1Or2Enc.
     *
     * Not optional at 239, whose opcodes reach 148. A server that leaves this
     * 0 and sends a high opcode does not lose one packet; the client reads the
     * second byte as the next opcode and never resynchronises.
     */
    int opcode_smart2;

    /** NULL = write the payloads torirs_server_encode.c has always written (the
     *  lc254-shaped 230 set). Non-NULL = a whole writer set; anything it does
     *  not name is refused. See the header comment. */
    const struct ToriRSServerWirePayload* payload;

    /**
     * The canonical packets this revision's writer set covers.
     *
     * NULL means "all of them", which is the 230 case: its payloads are
     * whatever the encoders already write and there is nothing to be missing.
     * When `payload` is non-NULL this list is the whitelist, and a packet
     * outside it is REFUSED at send rather than written with the other
     * revision's bytes.
     *
     * This exists because the alternative -- letting an un-transcribed packet
     * fall through to the 230 writer -- produces a packet that frames
     * correctly, passes the length check, and means something else. There is no
     * downstream symptom of that; there is a very obvious symptom of a packet
     * that never arrives.
     */
    const int* transcribed;
    int transcribed_count;

    /**
     * Did the payload writer just refuse the packet it was asked for?
     * Returns nonzero once (and clears) when it did. NULL: never.
     *
     * For a packet the revision HAS, aimed at something its client does not:
     * an interface, component, clientscript or varp beyond what the served
     * cache holds. The revision-1 client turns any exception while reading a
     * packet into a logout (Client.readPacket's catch), and a null component
     * or a varp past its 2000-slot array is exactly that -- so the writer
     * names the target once and writes nothing, and ToriRSServer_Send drops
     * the frame and counts it, as for a packet the revision lacks.
     */
    int (*take_veto)(void);
};

/**
 * The revision-239 wire index for a player pool slot.
 *
 * The pool is 0-based; the client's player table is **1..2047, with index 0
 * unused**. Those are different numbering schemes and conflating them is not a
 * cosmetic error:
 *
 *  - the GPI init block writes one low-resolution entry per index 1..2047
 *    EXCEPT the local one, so a local index of 0 skips nothing and writes 2047
 *    entries where the client reads 2046 — every entry after the first lands on
 *    the wrong slot and the block is two bytes too long;
 *  - PLAYER_INFO's high-resolution section is keyed on the same index;
 *  - and the login response has to state it, because the client learns which
 *    slot is itself from there and nowhere else.
 *
 * This is not merely the local-login index. Every revision-239 field that
 * names a player in the GPI namespace uses the same mapping, including
 * PLAYER_INFO updates and NPC Face.Entity blocks. One function keeps those
 * fields from disagreeing.
 */
static inline int
ToriRSServer_WirePlayerIndex(int pool_pid)
{
    return pool_pid + 1;
}

/** MESSAGE_PRIVATE as every OSRS wire writes it (see the hook). */
void
ToriRSServer_WireMessagePrivateOsrs(struct RsprotBuf* buf, const char* from, int world,
                                    int counter, int crown, uint8_t const* text, int text_len);

/** The three friends-chat writers every OSRS wire shares (RSProt's single
 *  222..242 rows; see the hooks above). */
void
ToriRSServer_WireFriendchatFullOsrs(struct RsprotBuf* buf, const char* owner, int64_t channel37,
                                    int kick_rank, const char* const* names, const int* worlds,
                                    const int* ranks, int count);
void
ToriRSServer_WireFriendchatUserOsrs(struct RsprotBuf* buf, const char* name, int world, int rank);
void
ToriRSServer_WireMessageFriendchannelOsrs(struct RsprotBuf* buf, const char* sender,
                                          int64_t channel37, int world, int counter, int crown,
                                          uint8_t const* text, int text_len);

/** The pool slot a revision-239 wire index names (the inverse of
 *  ToriRSServer_WirePlayerIndex), -1 for index 0, which names nobody. */
static inline int
ToriRSServer_WirePlayerPid(int wire_index)
{
    return wire_index - 1;
}

/** The revision-230 hybrid (wire/osrs230/osrs230_wire.c). */
const struct ToriRSServerWire*
ToriRSServer_Wire230(void);

/** The revision-239 wire (wire/osrs239/osrs239_wire.c). */
const struct ToriRSServerWire*
ToriRSServer_Wire239(void);

/** The revision-241 wire (wire/osrs241/osrs241_wire.c). */
const struct ToriRSServerWire*
ToriRSServer_Wire241(void);

/** The revision-242 wire (wire/osrs242/osrs242_wire.c). */
const struct ToriRSServerWire*
ToriRSServer_Wire242(void);

/** The revision-243 wire (wire/osrs243/osrs243_wire.c). */
const struct ToriRSServerWire*
ToriRSServer_Wire243(void);
/* osrs243's derived revisions, osrs243_<set> (the set's types joined with '_'
 * in RSCACHE_WIDE_* order; 3rd/rsprot/spec/tables/osrs243_<set>.ini): the same
 * wire with each wide type's ids four bytes. One per set a table file names. */
const struct ToriRSServerWire*
ToriRSServer_Wire243LocNpcObjSeqVarpVarbit(void);

/**
 * The wire a world with the wide set `wide` (RSCACHE_WIDE_*) speaks in place
 * of `wire`: `wire` itself for an empty set, osrs243's derived revision for
 * that set when `wire` is osrs243, else NULL (only osrs243 has wide layouts).
 */
const struct ToriRSServerWire*
ToriRSServer_WireForWideIds(
    const struct ToriRSServerWire* wire,
    uint32_t wide);

/** The osrs1 wire: Old School's 2013 launch client (wire/osrs1/osrs1_wire.c). */
const struct ToriRSServerWire*
ToriRSServer_Wire1(void);

static inline int
ToriRSServer_WireWevSeqFlag(const struct ToriRSServerWirePayload* payload)
{
    return payload->wev_seq_flag ? payload->wev_seq_flag : 0x1;
}

static inline int
ToriRSServer_WireWevOpsFlag(const struct ToriRSServerWirePayload* payload)
{
    return payload->wev_ops_flag ? payload->wev_ops_flag : 0x2;
}

/** "osrs1", "osrs230", "osrs239", "osrs241", "osrs242", "osrs243" or one of
 *  osrs243's derived revisions "osrs243_<set>"; NULL when unknown. */
const struct ToriRSServerWire*
ToriRSServer_WireByName(char const* name);

/** How many wires this server speaks; ToriRSServer_WireAt(0 .. count-1)
 *  lists them, each checked to state its per-revision values. */
int
ToriRSServer_WireCount(void);

const struct ToriRSServerWire*
ToriRSServer_WireAt(int index);

/** The default when nothing selects one: revision 239, the client's own
 *  (src/net/rev/osrs239/). The osrs230 hybrid stays selectable by name for the
 *  server's own self-tests; no client speaks it. */
const struct ToriRSServerWire*
ToriRSServer_WireDefault(void);

/**
 * Resolve `pkt_name` to a wire opcode, reporting an absent packet ONCE per
 * (revision, packet) rather than per send.
 *
 * The once-ness is the point. A packet the revision lacks is usually emitted
 * every tick, so a plain warning would bury the log and a silent drop would
 * hide a real gap. Returns -1 when the packet does not exist here.
 */
int
ToriRSServer_WireOpcode(const struct ToriRSServerWire* wire, int pkt_name);

/**
 * Decode a captured IF_OPENSUB payload in whichever layout this wire writes.
 *
 * Revisions disagree about both the order and the transforms of its three
 * fields, so a caller that reads the bytes itself is asserting about one
 * revision. Returns non-zero when the payload was long enough.
 */
/**
 * Decode an UPDATE_INV_FULL / UPDATE_INV_PARTIAL header.
 *
 * `*out_component` is -1 when the revision does not carry one — 239 addresses
 * these by inventory id and writes a sentinel in the component's place. Do not
 * read that -1 as a component. `*out_capacity` is -1 for the partial form.
 */
int
ToriRSServer_WireReadInvHeader(
    const struct ToriRSServerWire* wire,
    int pkt_name,
    const uint8_t* data,
    int len,
    int* out_component,
    int* out_container,
    int* out_capacity);

/**
 * Decode a captured VARP_SMALL / VARP_LARGE. The two forms put their fields in
 * different orders at 239 and the same order at 230, so `pkt_name` selects.
 */
int
ToriRSServer_WireReadVarp(
    const struct ToriRSServerWire* wire,
    int pkt_name,
    const uint8_t* data,
    int len,
    int* out_varp,
    int* out_value);

/**
 * Decode a captured IF_SETTEXT: the uid and the string swap places between
 * revisions, and the string's terminator differs with them.
 */
int
ToriRSServer_WireReadIfSettext(
    const struct ToriRSServerWire* wire,
    const uint8_t* data,
    int len,
    int* out_uid,
    char* out_text,
    int text_cap);

/**
 * Copy a captured MESSAGE_GAME's text out, in whichever layout this wire
 * writes. The string starts at a different offset per revision. Returns
 * non-zero on success.
 */
int
ToriRSServer_WireReadMessageGame(
    const struct ToriRSServerWire* wire,
    const uint8_t* data,
    int len,
    char* out_text,
    int text_cap);

/**
 * Decode a captured IF_SETEVENTS payload in this wire's layout.
 *
 * `out_events` is the CLASSIC mask: 239 splits it across two words and this
 * puts it back, so callers keep speaking the numbers the assertions use.
 */
int
ToriRSServer_WireReadIfSetevents(
    const struct ToriRSServerWire* wire,
    const uint8_t* data,
    int len,
    int* out_uid,
    int* out_start,
    int* out_end,
    uint32_t* out_events);

/**
 * Decode a captured RUNCLIENTSCRIPT payload, all-int arguments only.
 *
 * The type string's terminator differs by revision (newline at 230, NUL at
 * 239) and reading the wrong one shifts every argument silently. Returns
 * non-zero on success; 0 for a short payload or a non-int argument.
 */
int
ToriRSServer_WireReadRunClientscript(
    const struct ToriRSServerWire* wire,
    const uint8_t* data,
    int len,
    char* out_types,
    int types_cap,
    int* out_argv,
    int argv_cap,
    int* out_argc,
    int* out_script_id);

int
ToriRSServer_WireReadIfOpensub(
    const struct ToriRSServerWire* wire,
    const uint8_t* data,
    int len,
    int* out_group,
    int* out_uid,
    int* out_type);

/** Human-readable name for a canonical packet, for those same diagnostics. */
char const*
ToriRSServer_WirePktName(int pkt_name);

/**
 * 1 when this revision's writer set covers `pkt_name`.
 *
 * Always 1 for a wire with no `payload` (revision 230). For one with a payload
 * set, a 0 here reports once and then drops -- same policy and same reasoning
 * as an absent opcode.
 */
int
ToriRSServer_WireCanWrite(const struct ToriRSServerWire* wire, int pkt_name);

/**
 * Count one emission `wire` refused (no opcode at the revision, no writer, no
 * zone sub-code): once into the server-wide total and once into the session's
 * `session_counts` (a PKT_NAME_COUNT array, the player's `wire_drops`).
 * The first refusal of a name is already printed by ToriRSServer_WireOpcode /
 * ToriRSServer_WireCanWrite; this keeps the number.
 */
void
ToriRSServer_WireCountDrop(const struct ToriRSServerWire* wire, uint32_t* session_counts,
                           int pkt_name);

/** Print `counts` (PKT_NAME_COUNT entries) as a table headed `title`, nothing
 *  when every count is 0. */
void
ToriRSServer_WireDropTablePrint(const struct ToriRSServerWire* wire, char const* title,
                                uint32_t const* counts);

/** The server-wide totals since boot, for the table printed at shutdown. */
uint32_t const*
ToriRSServer_WireDropTotals(void);


#endif
