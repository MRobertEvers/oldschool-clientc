#include "game/settings_changes.h"

#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "game/rs_highlight.h"
#include "game/rs_prefs.h"
#include "mem/torirs_mem.h"
#include "playerdata/variables.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "telemetry/telemetry.h"

#include <assert.h>

struct ToriRS_Task*
GameCore_CreateSettingsLoadTask(struct GameCore* core)
{
    char const* const file = core->config.settings;

    assert(!core->settings);
    if( !file )
        return NULL;
    core->settings = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*core->settings));
    assert(core->settings);
    RS_Prefs_SetFile(core->settings, file);
    return CreateTask_PrefsLoad(core->settings, file);
}

void
GameCore_ApplySettings(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;

    if( !core->settings )
        return;
    RS_Prefs_ApplyToHost(core->settings, host);
    host->window_mode = host->default_window_mode;
    if( !ToriTelemetry_MasterFromEnvironment() )
        ToriTelemetry_SetMaster(
            !RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TELEMETRY_OFF));
}

/* The sliders read varps, and a 0 there is "muted" (v3: app_boot_seed_volume_varp). */
static void
init_volume_varps(struct GameCore* core)
{
    static struct
    {
        int varp;
        int kind;
        int option;
    } const volumes[] = {
        { RS_CS2_VARP_MASTER_VOLUME, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME },
        { RS_CS2_VARP_MUSIC_VOLUME,  RS_CS2_OPTION_GAME,   RS_CS2_GAMEOPTION_MUSIC_VOLUME    },
        { RS_CS2_VARP_SOUND_VOLUME,  RS_CS2_OPTION_GAME,   RS_CS2_GAMEOPTION_SOUND_VOLUME    },
        { RS_CS2_VARP_AREA_VOLUME,   RS_CS2_OPTION_GAME,   RS_CS2_GAMEOPTION_AREA_VOLUME     },
    };
    struct RS_CS2Host const* const host = core->cs2;

    if( GameCore_Is2004Interface(core) )
        return; /* the server has them, and these numbers are other things there */
    for( size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); i++ )
        if( PlayerData_HasVarp(core->player_data, volumes[i].varp) )
        {
            PlayerData_SetVarpOptimistic(
                core->player_data,
                volumes[i].varp,
                RS_CS2Host_GetOption(host, volumes[i].kind, volumes[i].option));
            GameCore_HandleVarpChanges(core);
        }
}

void
GameCore_StartTrackingSettings(struct GameCore* core)
{
    if( !core->settings )
        return;
    init_volume_varps(core);
    (void)RS_Prefs_CaptureFromHost(core->settings, core->cs2);
    RS_SaveDebounce_Clear(&core->settings->save);
}

static void
post_settings_save(struct GameCore* core)
{
    Strand_PostTask(
        core->save_strand, CreateTask_PrefsSave(core->settings, RS_Prefs_File(core->settings)));
}

/* Two rows of "All settings" are buttons: the cache's scripts say that one was pressed, and clear
 * nothing themselves. The npcs' and the tiles' groups are two kinds with one number. */
static void
handle_clear_buttons(struct GameCore* core)
{
    struct RevConfigRefs const* const refs = &core->revision->refs;
    int const tiles = RevConfigRefs_Get(refs, "setting", "clear_tile_markers");
    int const npcs = RevConfigRefs_Get(refs, "setting", "clear_npc_tags");
    int setting;
    int value;

    while( core->cs2 && RS_CS2Host_TakeSettingsAction(core->cs2, &setting, &value) )
        if( setting == tiles && tiles >= 0 )
            RS_HighlightClear(
                &core->cs2->tables->highlight, RS_HIGHLIGHT_TILE, RS_HIGHLIGHT_GROUP_TILE_MARKERS);
        else if( setting == npcs && npcs >= 0 )
            RS_HighlightClear(
                &core->cs2->tables->highlight, RS_HIGHLIGHT_NPC, RS_HIGHLIGHT_GROUP_NPC_TAGS);
}

void
GameCore_StepSettings(struct GameCore* core)
{
    struct RS_Prefs* const settings = core->settings;

    handle_clear_buttons(core);
    if( !settings || !core->cs2 || core->config.is_recording )
        return;
    if( RS_Prefs_CaptureFromHost(settings, core->cs2) )
        RS_SaveDebounce_Mark(&settings->save, core->step_count);
    else if( RS_SaveDebounce_Due(&settings->save, core->step_count, APP_PREFS_SAVE_SETTLE_TICKS) )
    {
        post_settings_save(core);
        RS_SaveDebounce_Clear(&settings->save);
    }
}

void
GameCore_SavePendingSettings(struct GameCore* core)
{
    if( core->settings && core->cs2 && !core->config.is_recording &&
        RS_SaveDebounce_Take(
            &core->settings->save, RS_Prefs_CaptureFromHost(core->settings, core->cs2)) )
        post_settings_save(core);
}
