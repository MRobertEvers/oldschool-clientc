#ifndef ENGINE_TORIRS_LOWMEM_H
#define ENGINE_TORIRS_LOWMEM_H

#include <stdint.h>

/*
 * THE REFERENCE CLIENT'S LOW-MEMORY MODE, as the parts of this client that act
 * on it read it.
 *
 * One switch, RevConfig `[memory] lowmem=1` (the reference's Client.setLowMem /
 * the deob's client.field831), and WHAT it switches on is the revision's:
 * RevConfig `[lowmem]` states each rule and its parameters (struct
 * RevConfigLowmemItem; revconfig/README.md has the table with its citations).
 * The 2004 clients and the Old School one share some rules and differ on
 * others -- 2004 builds only the player's level and draws no music, Old
 * School builds every level and keeps its sound, mono -- so none of this is a
 * revision branch: App_Init resolves the profile into this struct once and
 * hands each subsystem its copy.
 *
 * All zero is high memory: every field names what the mode turns ON, so a
 * consumer tests its own rule and nothing else. texture_size_max is the one
 * value that is never 0 (128 when the mode is off).
 *
 * A leaf: no RevConfig, no App -- the world builder, the cache provider, the
 * audio and the login read it.
 */

/** [lowmem] ground_colour_table= holds at most this many entries (the 2004
 *  clients' World.field330 / World3D.TEXTURE_HSL has 50). */
#define TORIRS_LOWMEM_GROUND_TABLE_MAX 64
/** [lowmem] full_build_squares= names at most this many map squares. */
#define TORIRS_LOWMEM_FULL_BUILD_SQUARES_MAX 8

/** [lowmem] ground_decor_keep= -- which ground decorations (shape 22) are
 *  still placed. */
enum ToriRS_LowMemDecorKeep
{
    /** LocType.active (the deob's class393.field4942 != 0). */
    TORIRS_LOWMEM_DECOR_KEEP_ACTIVE = 1 << 0,
    /** LocType.forcedecor, config opcode 73. */
    TORIRS_LOWMEM_DECOR_KEEP_FORCEDECOR = 1 << 1,
    /** A blocks-walk-only loc (interact type 1, opcode 27; the deob's
     *  class393.field4949 == 1). Old School only. */
    TORIRS_LOWMEM_DECOR_KEEP_BLOCKWALK = 1 << 2,
    /** A tile whose overlay is the 0xFF00FF "draw nothing" flo with no
     *  texture (deob class454.method10145). Old School only. */
    TORIRS_LOWMEM_DECOR_KEEP_HIDDEN_OVERLAY = 1 << 3,
};

/** [lowmem] floor_high_detail= -- what becomes of a floor on a tile flagged
 *  0x10 (RSCACHE_FLOFLAG_FORCE_HIGH_DETAIL). */
enum ToriRS_LowMemHighDetailFloor
{
    TORIRS_LOWMEM_FLOOR_KEEP = 0,
    /** Not built (ClientBuild.finishBuild 885). */
    TORIRS_LOWMEM_FLOOR_SKIP,
    /** Not built unless level 0 of its column is a bridge (0x2): deob
     *  rl4 664 / Statics 31195. */
    TORIRS_LOWMEM_FLOOR_SKIP_UNLESS_BRIDGE,
};

struct ToriRS_LowMem
{
    /** [memory] lowmem=1. Nothing below is set when it is 0. */
    uint8_t on;

    /** Textures wider than this are halved to it (Pix3D.unpackTextures).
     *  128 = none is (the mode off, or rev 239's TextureProvider, which is
     *  always 128). */
    int16_t texture_size_max;
    /** No texture scrolls (Client.textureRunAnims returns). */
    uint8_t texture_anim_off;

    /** A textured floor is drawn gouraud, coloured from the texture's
     *  average and the tile's light (World.java 928/947/1841; deob class155). */
    uint8_t ground_untextured;
    /** Its colour: 1 = the table below, by texture id (World.field330);
     *  0 = the texture's own average (the deob's class145.field2181). */
    uint8_t ground_colour_from_table;
    /** The lightness blend's divisor: 160 (World.method93, which reads the
     *  light inverted) or 128 (deob class112.method3919). */
    uint16_t ground_light_divisor;
    uint8_t ground_colour_table_count;
    uint16_t ground_colour_table[TORIRS_LOWMEM_GROUND_TABLE_MAX];

    /** 1: a shape-22 loc is placed only when a ground_decor_keep bit holds
     *  (ClientBuild.addLoc 500; deob class454.method10145). Its model is not
     *  fetched either (ClientBuild.checkLocations 231; deob Statics 24992). */
    uint8_t ground_decor_filter;
    uint8_t ground_decor_keep; /* enum ToriRS_LowMemDecorKeep bits */

    uint8_t floor_high_detail; /* enum ToriRS_LowMemHighDetailFloor */
    /** A loc on a 0x10 tile is not placed (ClientBuild.addLoc 480). */
    uint8_t loc_high_detail_skip;
    /** A loc is drawn with its low-detail model table, the last one its
     *  record states, where it states more than one (ToriRS_Location's
     *  low_detail). The client keeps a record's first table and, in low
     *  memory, lets each later one replace it: deob class393 438/454
     *  `var4 != null && !field4926` skips it (RuneLite 1.12.33; rev 242
     *  class406 536/562 the same). */
    uint8_t loc_low_detail_models;
    /** Only the player's level is built: a tile whose VisBelow draw level is
     *  not it has no floor and no locs (ClientBuild.addLoc 480, finishBuild
     *  885), the scene starts at that level (World.fillBaseLevel), and a
     *  level change rebuilds ("Loading - please wait.", Client.checkMinimap
     *  5838). */
    uint8_t build_current_level;
    /** Map squares, (x << 8) | z, whose presence in a build turns
     *  build_current_level off for it (Client.mapBuild 5913: 33,71..73). */
    uint8_t full_build_square_count;
    uint16_t full_build_squares[TORIRS_LOWMEM_FULL_BUILD_SQUARES_MAX];
    /** A loc change for another level than the player's is dropped
     *  (Client.locChangeUnchecked 7811). */
    uint8_t loc_change_other_level_ignored;

    /** After a map build every resident model whose model_index use flags
     *  share no bit with unload_models_keep_use is dropped (Client.mapBuild
     *  5961: `(getModelUse & 0x79) == 0` -> Model.unload). */
    uint8_t unload_models;
    uint8_t unload_models_keep_use;

    /** More players than this in view: one standing idle (its secondary seq
     *  is its ready seq) draws without its spotanim or attached loc model
     *  (Client 5164; deob Statics 41399). 0 = the rule is off. */
    uint16_t crowd_players;
    /** ...and without its own animation (2004: ClientPlayer.getTempModel
     *  returns the unanimated body; the deob's class60 still animates it). */
    uint8_t crowd_idle_static;

    /** No sound effect is queued (Client 7230, 7702). */
    uint8_t no_sound;
    /** No song or jingle is requested (Client 4709, 7205, 7217). */
    uint8_t no_music;
    /** The PCM player opens mono (deob Statics 31764: `!client.field831`). */
    uint8_t mono;
    /** The login block states the mode (Client 2968 p1(lowMem); deob
     *  client.java 1349, bit 0 of the client-settings byte). */
    uint8_t login_flag;
};

#endif
