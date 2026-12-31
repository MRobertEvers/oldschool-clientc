#ifndef SRC_APP_APP_SCENE_H
#define SRC_APP_APP_SCENE_H

/*
 * Which scene the client is in, and the one place a scene's own assets are
 * made and released.
 *
 * A scene is a whole tree the client roots and the assets that tree, and only
 * that tree, draws: the title screen's backdrop and its fire belong to the
 * title, and an in-game session has no use for a byte of them. Before this,
 * nothing said so -- the title art was loaded by the title bake and then left
 * resident for the rest of the session: 2.6 MB of a 64 MB machine on
 * LostCity 289.
 *
 * The scene changes at exactly three places, the three that root a new kind of
 * tree (app/app_boot.c):
 *
 *   App_BootGameframeThenTitle   -> APP_SCENE_BOOT   the warm-up gameframe bake
 *   App_OpenTitleScreen          -> APP_SCENE_TITLE  boot's end, every logout
 *   App_OpenRootInterface        -> APP_SCENE_GAME   a login, or a profile
 *                                                    with no title screen
 *
 * Each calls App_SceneEnter before its bake starts. A re-root inside the same
 * scene -- the Fixed/Resizable remount, a title rebake for a new window size --
 * enters the scene it is already in, which is not a change and runs nothing.
 *
 * What a scene owns is declared in ONE table, k_app_scene_steps in
 * app/app_scene.c: a row per thing, naming the scene it belongs to and up to
 * three hooks --
 *
 *   enter  the scene is entered, before its tree is baked;
 *   ready  a bake of the scene has settled (its art is resident now);
 *   leave  the scene is left, before the next scene's tree is baked.
 *
 * A subsystem with something to release adds a row there and nowhere else, so
 * "what does leaving the title free, and what makes it again?" is answered by
 * reading one table. That table, not the call sites, is the documentation.
 *
 * This is the App layer's, like AppScreen's transitions (game/rs_client_phase.h)
 * are: a scene is coarser than a screen. The title scene is AppScreen's TITLE
 * and CONNECTING both -- the login handshake draws over the title tree -- and
 * the scene does not change until the gameframe actually roots.
 */

struct App;

enum AppScene
{
    /** Nothing rooted yet: App_Init's value, before the first bake. */
    APP_SCENE_NONE = 0,
    /** The warm-up gameframe bake that fills the caches before the title
     *  screen is offered (App_BootGameframeThenTitle). Owns nothing. */
    APP_SCENE_BOOT,
    /** The title tree: every title screen, and the handshake drawn over it. */
    APP_SCENE_TITLE,
    /** The gameframe: a session in the world. */
    APP_SCENE_GAME,
};

/**
 * Move to `scene`: the old scene's `leave` hooks, then the new one's `enter`
 * hooks. Entering the scene the client is already in runs nothing.
 *
 * Called by the three tree-rooting functions above, before their bake.
 */
void
App_SceneEnter(
    struct App* app,
    enum AppScene scene);

/**
 * A bake of the current scene settled: its `ready` hooks. Called every time
 * one does (a rebake for a new window size settles again), so a ready hook
 * must be a no-op when what it makes is already there.
 */
void
App_SceneReady(struct App* app);

/** The scene the client is in. */
enum AppScene
App_Scene(struct App const* app);

/** "none", "boot", "title" or "game": for a log line. */
char const*
App_SceneName(enum AppScene scene);

#endif /* SRC_APP_APP_SCENE_H */
