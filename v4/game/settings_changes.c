/* GameCore's side of the module settings/: when the saved ones are read and written, and whom a
 * change concerns (settings_changes.h). */
#include "game/settings_changes.h"

#include "game/background_tasks.h"
#include "game/core.h"
#include "game/gameframe_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_highlight.h"
#include "game/rs_marked_tiles.h"
#include "game/rs_prefs.h"
#include "game/sound_changes.h"
#include "game/worldmap_changes.h"
#include "playerdata/variables.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "settings/saved_settings.h"
#include "settings/settings.h"
#include "settings/settings_panel.h"
#include "telemetry/telemetry.h"

#include <assert.h>

/* ---- the changes ---- */

/* As v3's client (app_apply_brightness). The round map's ground has it from the next map on. */
static void
apply_brightness(struct GameCore* core)
{
    /* It has no such slider: one that was saved elsewhere could not be changed there. */
    if( GameCore_Is2004Interface(core) )
        return;
    if( Scene_SetBrightness(core->scene, Settings_GetBrightness(core->settings)) )
        GameCore_FreeWorldMap(core);
}

void
GameCore_HandleSettingsChanges(struct GameCore* core)
{
    enum SettingsChange change;

    assert(core);
    while( Settings_TakeChange(core->settings, &change) )
        if( change == SETTINGS_VOLUMES )
            GameCore_ApplyVolumeSettings(core);
        else if( change == SETTINGS_WORKER_THREAD )
            Background_SetThreadAllowed(
                core->background, Settings_IsWorkerThreadAllowed(core->settings));
        else if( change == SETTINGS_BRIGHTNESS )
            apply_brightness(core);
}

/* The sliders of "All settings" are varps, whose numbers are the client's own. */
static int const k_volume_varps[VOLUME_COUNT] = {
    [VOLUME_MASTER] = RS_CS2_VARP_MASTER_VOLUME,
    [VOLUME_MUSIC] = RS_CS2_VARP_MUSIC_VOLUME,
    [VOLUME_EFFECTS] = RS_CS2_VARP_SOUND_VOLUME,
    [VOLUME_AREA] = RS_CS2_VARP_AREA_VOLUME,
};

/* VOLUME_COUNT: none. The sounds of places have a second slider, and a switch between the two. */
static enum SettingsVolume
find_volume_set_by_varp(int varp)
{
    int volume = 0;

    if( varp == RS_CS2_VARP_AREA_OVERRIDE_ENABLED || varp == RS_CS2_VARP_AREA_OVERRIDE_VOLUME )
        return VOLUME_AREA;
    while( volume < VOLUME_COUNT && k_volume_varps[volume] != varp )
        volume++;
    return (enum SettingsVolume)volume;
}

void
GameCore_ApplyVolumeVarp(
    struct GameCore* core,
    int varp)
{
    struct PlayerData const* const data = core->player_data;
    enum SettingsVolume const volume = find_volume_set_by_varp(varp);

    if( volume == VOLUME_COUNT )
        return;
    varp = k_volume_varps[volume];
    if( volume == VOLUME_AREA && PlayerData_GetVarp(data, RS_CS2_VARP_AREA_OVERRIDE_ENABLED) == 1 )
        varp = RS_CS2_VARP_AREA_OVERRIDE_VOLUME;
    Settings_SetVolume(core->settings, volume, PlayerData_GetVarp(data, varp));
    GameCore_HandleSettingsChanges(core);
}

/* ---- the saved ones ---- */

struct ToriRS_Task*
GameCore_CreateSettingsLoadTask(struct GameCore* core)
{
    if( !core->config.settings )
        return NULL;
    return CreateTask_PrefsLoad(Settings_GetSavedRows(core->settings), core->config.settings);
}

struct ToriRS_Task*
GameCore_CreateMarkedTilesLoadTask(struct GameCore* core)
{
    RS_MarkedTiles_SetFile(&core->marked_tiles, core->config.settings);
    return CreateTask_MarkedTilesLoad(&core->marked_tiles);
}

void
GameCore_RestoreMarkedTiles(struct GameCore* core)
{
    RS_MarkedTiles_Restore(&core->marked_tiles, &core->cs2->tables->highlight);
}

void
GameCore_ApplySavedSettings(struct GameCore* core)
{
    if( !core->config.settings )
        return;
    Settings_ApplySavedRows(core->settings);
    GameCore_HandleSettingsChanges(core);
    if( !ToriTelemetry_MasterFromEnvironment() )
        ToriTelemetry_SetMaster(Settings_IsTelemetryOn(core->settings));
}

/* A slider's varp that is 0 is "muted" (v3: app_boot_seed_volume_varp). */
static void
init_volume_varps(struct GameCore* core)
{
    if( GameCore_Is2004Interface(core) )
        return; /* the server has them, and these numbers are other things there */
    for( int i = 0; i < VOLUME_COUNT; i++ )
        if( PlayerData_HasVarp(core->player_data, k_volume_varps[i]) )
        {
            PlayerData_SetVarpOptimistic(
                core->player_data,
                k_volume_varps[i],
                Settings_GetVolume(core->settings, (enum SettingsVolume)i));
            GameCore_HandleVarpChanges(core);
        }
}

void
GameCore_StartSavingSettings(struct GameCore* core)
{
    if( !core->config.settings )
        return;
    init_volume_varps(core);
    Settings_StartSaving(core->settings);
}

void
GameCore_ApplyDeviceCheck(struct GameCore* core)
{
    if( core->config.chosen_max_fps > 0 )
        Settings_SetMaxFps(core->settings, core->config.chosen_max_fps);
    if( core->config.chosen_renderer > 0 )
        Settings_ChooseRenderer(core->settings, core->config.chosen_renderer);
}

/* What a recording sets is its player's. */
static bool
is_saving_settings(struct GameCore const* core)
{
    return core->config.settings && Settings_AreInUse(core->settings) && !core->config.is_recording;
}

static void
post_settings_save(struct GameCore* core)
{
    Strand_PostTask(
        core->save_strand,
        CreateTask_PrefsSave(Settings_GetSavedRows(core->settings), core->config.settings));
}

static void
post_marked_tiles_save(struct GameCore* core)
{
    Strand_PostTask(
        core->save_strand,
        CreateTask_MarkedTilesSave(&core->marked_tiles, &core->cs2->tables->highlight));
}

void
GameCore_SavePendingSettings(struct GameCore* core)
{
    if( is_saving_settings(core) && Settings_TakeUnsavedChange(core->settings) )
        post_settings_save(core);
    if( is_saving_settings(core) &&
        RS_MarkedTiles_TakeUnsaved(&core->marked_tiles, &core->cs2->tables->highlight) )
        post_marked_tiles_save(core);
}

/* ---- a step ---- */

/* Two rows of "All settings" are buttons: the cache's scripts say that one was pressed, and clear
 * nothing themselves. The npcs' and the tiles' groups are two kinds with one number. */
static void
handle_clear_buttons(struct GameCore* core)
{
    struct RevConfigRefs const* const refs = &core->revision->refs;
    int const tiles = RevConfigRefs_Get(refs, "setting", "clear_tile_markers");
    int const npcs = RevConfigRefs_Get(refs, "setting", "clear_npc_tags");
    int row;
    int value;

    while( Settings_TakePressedRow(core->settings, &row, &value) )
        if( row == tiles && tiles >= 0 )
            RS_HighlightClear(
                &core->cs2->tables->highlight, RS_HIGHLIGHT_TILE, RS_HIGHLIGHT_GROUP_TILE_MARKERS);
        else if( row == npcs && npcs >= 0 )
            RS_HighlightClear(
                &core->cs2->tables->highlight, RS_HIGHLIGHT_NPC, RS_HIGHLIGHT_GROUP_NPC_TAGS);
}

void
GameCore_StepSettings(struct GameCore* core)
{
    if( !Settings_AreInUse(core->settings) )
        return;
    handle_clear_buttons(core);
    if( is_saving_settings(core) && Settings_IsSaveDue(core->settings, core->step_count) )
        post_settings_save(core);
    if( is_saving_settings(core) &&
        RS_MarkedTiles_IsSaveDue(
            &core->marked_tiles, &core->cs2->tables->highlight, core->step_count) )
        post_marked_tiles_save(core);
}
