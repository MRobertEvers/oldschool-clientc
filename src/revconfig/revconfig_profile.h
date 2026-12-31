#ifndef REVCONFIG_PROFILE_H
#define REVCONFIG_PROFILE_H

#include "revconfig.h"

/*
 * The `[features]`, `[camera]` and `[frame]` sections of one boot, merged
 * across every RevConfig source and kept for the life of the client.
 *
 * The sibling of RevConfigRefs, and here for the same reason: the UI manifest
 * is built inside Task_UITreeBuild and freed with it, but these answers are
 * read all session — the era table decides how every click routes, the camera
 * policy is consulted on every wheel notch and every middle-button drag. So the
 * App parses the same sources once into this struct and holds it.
 *
 * Where RevConfigRefs answers "which id is that, on THIS cache", this answers
 * "how does THIS revision's client behave". Both are facts about the revision,
 * which is why they are stated in the revision profile rather than in each of
 * the boot manifests that share it — rs245_2lc's file serves 254, 289 and 377.
 *
 * Nothing here is resolved to an enum: `era`, `mover` and
 * `ground_click_nearest` are carried as the names the INI spelled, because
 * this module is a leaf and src/features/features.h owns the spellings. The
 * App resolves them, with the manifest's `[features:boot]` and the
 * TORIRS_FEATURES_* env vars layered on top.
 */
struct RevConfigProfile
{
    /** `[features]`. Every member carries its own "not stated" sentinel; see
     *  struct RevConfigFeaturesItem. */
    struct RevConfigFeaturesItem features;

    /** `[camera]`, fully resolved: RevConfigProfile_Init seeds one default per
     *  key and a stated key replaces exactly that one. Read directly — the
     *  has_* flags are the merge's own bookkeeping (they also say whether a
     *  band end is still derived from `rest`) and mean nothing to a reader. */
    struct RevConfigCameraItem camera;

    /** `[frame]`, fully resolved: no cap and revconfig as its owner until a
     *  profile says otherwise. @see struct RevConfigFrameItem */
    struct RevConfigFrameItem frame;

    /** `[memory]`, merged per key (later wins). No defaults: every key is required
     *  but the three with a function below, and RevConfigProfile_RequireMemory is
     *  what says so.
     *  @see struct RevConfigMemoryItem */
    struct RevConfigMemoryItem memory;

    /** `[detail]`, merged per key (later wins). Required, every rule:
     *  RevConfigProfile_RequireDetail says so.
     *  @see struct RevConfigDetailItem */
    struct RevConfigDetailItem detail;
    /** `[music]`: for songs that are General MIDI (@see struct
     *  RevConfigMusicItem). No `soundfont` and no `soundfont_file`: none are. */
    struct RevConfigMusicItem music;

    /** `[pack] revconfig = <name>` of the client revconfig entry
     *  (`client_revconfig_<rev>.ini`): the file name of the pack revconfig whose
     *  client cache this profile expects, e.g. `pack_revconfig_osrs243.ini` --
     *  a name, never a path, since a shipped client has no content tree. The
     *  same name the server revconfig's `[server] pack_revconfig` resolves to.
     *  "" when the entry names none (a revision with no pack revconfig: the dat1
     *  caches). Today the client states it in the log and holds it for the
     *  stamp agreement (docs/PACK_REVCONFIG.md, "Agreement between client and
     *  server"); nothing else reads it. */
    char pack_revconfig[128];
};

/** Seed the defaults: no feature stated, and the camera
 *  this tree shipped with (wheel zoom over REVCONFIG_CAMERA_ZOOM_DEFAULT_MIN..MAX,
 *  middle button and arrow keys both live). A profile that says nothing
 *  therefore changes nothing. */
void
RevConfigProfile_Init(struct RevConfigProfile* profile);

/**
 * Merge every `[features]` / `[camera]` / `[frame]` item in `items` into
 * `profile`.
 *
 * Per KEY, later wins — the same rule RevConfigRefs uses for ids, so a boot
 * manifest's inline `[revconfig:camera]` can move the zoom band without
 * restating the controls the shared profile already chose.
 */
void
RevConfigProfile_AddItems(
    struct RevConfigProfile* profile,
    struct RevConfigItemBuffer const* items);

/**
 * Parse the three RevConfig sources a boot manifest can name, in load order.
 * Any of them may be NULL or "". `inline_ini` is read under the `revconfig`
 * section prefix, i.e. it is the boot manifest itself.
 *
 * `[pack]` is read from `cache_ini` alone, the client revconfig entry: its one
 * key `revconfig` fills profile->pack_revconfig. Any other key in `[pack]`, or
 * a value that is empty or holds a directory separator, is a configuration
 * fault: it is named, and the client aborts, in every build.
 */
void
RevConfigProfile_LoadSources(
    struct RevConfigProfile* profile,
    char const* ui_ini,
    char const* cache_ini,
    char const* inline_ini);

/** `[memory] cache_skeletal_mb`, or what a profile that leaves it out has. */
#define REVCONFIG_CACHE_SKELETAL_MB 16

int
RevConfigProfile_CacheSkeletalMb(struct RevConfigProfile const* profile);

/** `[memory] cache_npc_bodies_kb`, in bytes. A profile that leaves it out has 23 bodies
 *  of a 2004 client, 16 KB each, whose 64 MB have no more to give. */
#define REVCONFIG_CACHE_NPC_BODIES_KB 384

size_t
RevConfigProfile_CacheNpcBodiesBytes(struct RevConfigProfile const* profile);

/** `[memory] keep_texture_archive`; 1 when left out. */
int
RevConfigProfile_KeepsTextureArchive(struct RevConfigProfile const* profile);

/**
 * Refuse to go on unless the merged profile states every `[memory]` key.
 *
 * A configuration fault, not a caller's: it names each missing key and the
 * three sources it may be stated in, then aborts -- in every build, because
 * the shipped one compiles asserts out and a heap of 0 MB is not a state
 * anything downstream can run in.
 */
void
RevConfigProfile_RequireMemory(
    struct RevConfigProfile const* profile,
    char const* ui_ini,
    char const* cache_ini);

/** Refuse to go on when `[music]` names a SoundFont and not both of its rules. */
void
RevConfigProfile_RequireMusic(struct RevConfigProfile const* profile);

/**
 * Refuse to go on when a `[frame]` work_slice key was given what it does not take: the
 * line that said so stands above, then abort, in every build. TORIRS_WORK_SLICE_FPS, for
 * a test, is over every source of work_slice_fps and held to the same.
 */
void
RevConfigProfile_RequireFrame(struct RevConfigProfile* profile);

/**
 * Refuse to go on unless the merged profile states every `[features]` key that
 * has no default: `inv_component_mirror`, `rebuild_keys_skip_tutorial_squares`, `wide_ids`,
 * `actor_spotanims`. A configuration fault: it names the
 * key and the sources, then aborts, in every build.
 */
void
RevConfigProfile_RequireFeatures(
    struct RevConfigProfile const* profile,
    char const* ui_ini,
    char const* cache_ini);

/**
 * Refuse to go on unless the merged profile states every `[detail]` rule, and how
 * each that is on is done (ground_colour with ground_untextured=1, say): the
 * client does exactly what the section says, and a missing rule has no default to
 * fall back on. Names each missing key, then aborts, in every build.
 */
void
RevConfigProfile_RequireDetail(
    struct RevConfigProfile const* profile,
    char const* ui_ini,
    char const* cache_ini);

/** Clamp a live zoom into `zoom_closest..zoom_furthest`. The band is always
 *  real, so this narrows a value the wheel moved; it never pins the camera.
 *  Pinning is the player's REVCONFIG_CAMERA_WHEEL_PINNED, not a band of one. */
int
RevConfigProfile_CameraClampZoom(
    struct RevConfigProfile const* profile,
    int height);

#endif
