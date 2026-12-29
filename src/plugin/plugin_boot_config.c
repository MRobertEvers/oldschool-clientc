#include "plugin/plugin_boot_config.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void
PluginBootConfig_Decide(
    struct PluginBootConfig* cfg,
    int manifest_none,
    int manifest_on,
    char const* env,
    int compat)
{
    assert(cfg);
    cfg->none = env ? strcmp(env, "none") == 0 : manifest_none != 0;
    cfg->user_plugins = !cfg->none && !compat && (env ? atoi(env) != 0 : manifest_on != 0);
}

int
PluginBootConfig_UserPlugins(struct PluginBootConfig const* cfg)
{
    assert(cfg);
    return cfg->user_plugins;
}

void
PluginBootConfig_SetPrefsPath(
    struct PluginBootConfig* cfg,
    char const* path)
{
    assert(cfg);
    cfg->prefs_path = path;
}

char const*
PluginBootConfig_PrefsPath(struct PluginBootConfig const* cfg)
{
    assert(cfg);
    return cfg->prefs_path;
}

bool
PluginBootConfig_CaptureFeatures(
    struct PluginBootConfig* cfg,
    struct ToriRS_FeatureTable const* table,
    struct RevConfigCameraItem const* camera)
{
    assert(cfg);
    assert(table);
    assert(camera);

    if( cfg->feature_boot_valid )
        return false;
    cfg->feature_boot = *table;
    cfg->feature_boot_camera = *camera;
    cfg->feature_boot_valid = true;
    return true;
}

bool
PluginBootConfig_FeaturesCaptured(struct PluginBootConfig const* cfg)
{
    assert(cfg);
    return cfg->feature_boot_valid;
}

struct ToriRS_FeatureTable*
PluginBootConfig_FeatureTable(struct PluginBootConfig* cfg)
{
    assert(cfg);
    assert(cfg->feature_boot_valid);
    return &cfg->feature_boot;
}

struct RevConfigCameraItem*
PluginBootConfig_FeatureCamera(struct PluginBootConfig* cfg)
{
    assert(cfg);
    assert(cfg->feature_boot_valid);
    return &cfg->feature_boot_camera;
}
