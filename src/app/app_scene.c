/*
 * Scenes: which tree the client has rooted, and what each one owns.
 *
 * One translation unit of the App layer; @see app/app_scene.h for what a
 * scene is and where it changes. Everything a scene owns is a row of
 * k_app_scene_steps below, and that table is the whole answer to "what is
 * freed when the client leaves this scene, and what makes it again".
 */

#include "app/app_internal.h"
#include "app/app_scene.h"

#include <assert.h>

struct AppSceneStep
{
    /** The scene this row's asset belongs to. */
    enum AppScene scene;
    /** What the row makes and frees, in a few words: the log says it. */
    char const* what;
    /** The scene is entered, before its tree is baked. NULL: nothing to do. */
    void (*enter)(struct App* app);
    /** A bake of the scene settled. Must be a no-op when already made. */
    void (*ready)(struct App* app);
    /** The scene is left, before the next scene's tree is baked. Releases
     *  the memory, not just the drawing: whatever registry holds the asset
     *  (the provider's tables, the bridge's map, the toridraw scene) lets go
     *  of it here. */
    void (*leave)(struct App* app);
};

/*
 * Every scene-owned asset, one row each.
 *
 * Enter and ready run top-down, leave bottom-up, so a row may depend on the
 * rows above it: what is made last is released first.
 *
 * BOOT and GAME have no rows. The warm-up bake's tree is thrown away by the
 * title swap and everything it loaded is shared with the game; the game's
 * own memory (the world, its scenes, the entity pools) has its own
 * lifecycle in the world module and a logout already tears it down.
 */
static struct AppSceneStep const k_app_scene_steps[] = {
    /*
     * The title's art: every sprite RevConfig tags `group=title` that the
     * client composes itself -- the backdrop (title.jpg plus its mirror, or
     * titlewide.png), and on the jag lanes titlebox, titlebutton, logo and the
     * runes, read out of the title archive. 2.3 MB on LostCity 289, 1.5 MB
     * of it the 765x503 backdrop.
     *
     * Enter is not a hook here because the bake already is one: the title
     * bake's asset pass (Task_UIBuilderAssetsLoad) loads every group=title
     * sprite that is not resident, so the title tree a logout bakes loads them
     * again exactly as the boot did, and draws the same screen.
     *
     * Fonts read out of the same archive are NOT title art: the gameframe
     * draws with them too, and their sections carry no group.
     */
    { APP_SCENE_TITLE, "title art (group=title sprites)", NULL, NULL, app_title_art_release },
    /*
     * The braziers: the fire simulation (TitleFlames, four 128 KB buffers)
     * and the two scene sprites it uploads every frame it advances
     * (UITREE_SCENE_TITLE_FLAME_LEFT_ID / _RIGHT_ID, 128x265 each).
     *
     * Lit when a title bake settles, because the fire is cut from the
     * backdrop's pixels and those arrive with the bake; put out, and the two
     * scene slots emptied, when the title is left. After the art in the
     * table, so it is released before the picture it burns in front of.
     */
    { APP_SCENE_TITLE, "title flames", NULL, app_title_flames_start, app_title_flames_release },
};

#define APP_SCENE_STEP_COUNT ((int)(sizeof(k_app_scene_steps) / sizeof(k_app_scene_steps[0])))

char const*
App_SceneName(enum AppScene scene)
{
    if( scene == APP_SCENE_BOOT )
        return "boot";
    if( scene == APP_SCENE_TITLE )
        return "title";
    if( scene == APP_SCENE_GAME )
        return "game";
    return "none";
}

enum AppScene
App_Scene(struct App const* app)
{
    assert(app);
    return app->current_scene;
}

void
App_SceneEnter(
    struct App* app,
    enum AppScene scene)
{
    enum AppScene from;

    assert(app);
    from = app->current_scene;
    if( scene == from )
        return;

    TORIRS_LOG("scene: %s -> %s\n", App_SceneName(from), App_SceneName(scene));
    for( int i = APP_SCENE_STEP_COUNT - 1; i >= 0; i-- )
    {
        struct AppSceneStep const* step = &k_app_scene_steps[i];
        if( step->scene == from && step->leave )
            step->leave(app);
    }
    app->current_scene = scene;
    for( int i = 0; i < APP_SCENE_STEP_COUNT; i++ )
    {
        struct AppSceneStep const* step = &k_app_scene_steps[i];
        if( step->scene == scene && step->enter )
            step->enter(app);
    }
}

void
App_SceneReady(struct App* app)
{
    assert(app);
    for( int i = 0; i < APP_SCENE_STEP_COUNT; i++ )
    {
        struct AppSceneStep const* step = &k_app_scene_steps[i];
        if( step->scene == app->current_scene && step->ready )
            step->ready(app);
    }
}
