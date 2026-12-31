#include "plugins/plugins.h"

#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"
#include "plugin/porcelain/torirs_porcelain.h"
#include "plugin/task_plugin_io.h"
#include "plugin/torirs_plugin_drive.h"
#include "plugin/torirs_plugin_registry.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* v3's: a plugin that writes at every tick is no write to the disk at every
 * tick. */
#define SAVE_SETTLES 100

bool
Plugins_SettingsSayAnything(char const* path)
{
    static char const flags[] = "[plugin:feature-flags]";
    char line[1024];
    bool of_flags = false;
    bool any = false;
    FILE* file;

    assert(path);
    file = fopen(path, "r");
    while( file && !any && fgets(line, sizeof(line), file) )
        if( line[0] == '[' )
            of_flags = strncmp(line, flags, strlen(flags)) == 0;
        else if( strncmp(line, "enabled=", 8) == 0 )
            any = atoi(line + 8) != 0;
        else
            any = of_flags && line[0] != ';' && strchr(line, '=');
    if( file )
        fclose(file);
    return any;
}

struct Plugins*
Plugins_New(
    struct ToriRS_PluginEngine const* answers,
    bool all,
    char const* settings)
{
    struct Plugins* const p = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*p));

    assert(p);
    assert(answers);
    assert(answers->user);
    if( settings )
        snprintf(p->settings, sizeof(p->settings), "%s", settings);
    p->marked_locs_of = -1;
    p->host = PluginHost_New(answers);
    PluginHost_SetPorcelain(ToriRS_PorcelainApiTable());
    if( all )
        PluginRegistry_RegisterAll(p->host);
    else
        PluginRegistry_RegisterBuiltins(p->host);
    return p;
}

void
Plugins_Free(struct Plugins* p)
{
    if( !p )
        return;
    PluginHost_Free(p->host); /* each stops first, and lets go of what it holds */
    if( p->shapes )
        for( int i = 0; i < PLUGIN_GEOMETRY_MODELS_MAX; i++ )
            ToriRS_ModelFree(p->shapes->of.models[i].model);
    if( p->shapes )
        for( int i = 0; i < PLUGIN_GEOMETRY_MESHES_MAX; i++ )
            ToriRS_PluginMeshRelease(&p->shapes->of.meshes[i]);
    if( p->shapes )
        ToriMem_Free(ToriMem_Plugins(), p->shapes->gone);
    ToriMem_Free(ToriMem_Plugins(), p->shapes);
    PluginDrawing_Free(&p->over_world);
    PluginDrawing_Free(&p->over_all);
    ToriMem_Free(ToriMem_Plugins(), p->on_panel.wells);
    PluginDrawing_Free(&p->on_panel);
    PluginDrawing_Free(&p->on_ground);
    ToriMem_Free(ToriMem_Plugins(), p->marks);
    ToriMem_Free(ToriMem_Plugins(), p->placed);
    ToriMem_Free(ToriMem_Plugins(), p->telemetry);
    ToriMem_Free(ToriMem_Plugins(), p->items);
    ToriMem_Free(ToriMem_Plugins(), p->shots);
    ToriMem_Free(ToriMem_Plugins(), p->marked.items);
    ToriMem_Free(ToriMem_Plugins(), p->marked_locs.items);
    ToriMem_Free(ToriMem_Plugins(), p->triangles);
    ToriMem_Free(ToriMem_Plugins(), p);
}

bool
Plugins_SaveDue(
    struct Plugins* p,
    uint64_t now)
{
    assert(p);
    if( !p->settings[0] )
        return false;
    if( PluginHost_ConfigDirty(p->host) )
    {
        PluginHost_ConfigClearDirty(p->host);
        RS_SaveDebounce_Mark(&p->save, now);
        return false;
    }
    if( !RS_SaveDebounce_Due(&p->save, now, SAVE_SETTLES) )
        return false;
    RS_SaveDebounce_Clear(&p->save);
    return true;
}

bool
Plugins_FilePath(
    struct Plugins const* p,
    char const* plugin,
    char const* name,
    char* out,
    int size)
{
    char const* slash;
    int length;

    assert(p);
    assert(plugin);
    assert(name);
    assert(out);
    assert(size > 0);
    out[0] = '\0';
    if( !p->settings[0] )
        return false;
    slash = strrchr(p->settings, '/');
    length = slash ? (int)(slash - p->settings) + 1 : 0;
    snprintf(
        out,
        (size_t)size,
        "%.*s%s/%s/%s",
        length,
        p->settings,
        PLUGIN_ASSET_SAVED_DIR,
        plugin,
        name);
    return true;
}

void
Plugins_NoteLocAnim(
    struct Plugins* p,
    struct ToriRS_LocAnimSnapshot const* anim)
{
    assert(p);
    assert(anim);
    if( p->loc_anim_count == PLUGIN_LOC_ANIMS )
        memmove(
            p->loc_anims, p->loc_anims + 1, (size_t)(--p->loc_anim_count) * sizeof(*p->loc_anims));
    p->loc_anims[p->loc_anim_count++] = *anim;
}

void
Plugins_AddMark(
    struct Plugins* p,
    struct PluginMark const* mark)
{
    assert(p);
    assert(mark);
    if( p->mark_count == p->mark_cap )
    {
        p->mark_cap = p->mark_cap ? p->mark_cap * 2 : 32;
        p->marks =
            ToriMem_Realloc(ToriMem_Plugins(), p->marks, (size_t)p->mark_cap * sizeof(*p->marks));
        assert(p->marks);
    }
    p->marks[p->mark_count++] = *mark;
}

/* ---- v3's test driver is not in this client ----
 * Its scripts are made of parts, and v3's boot Task asks how many. */

int
PluginDrive_ScriptPartCount(char const* name)
{
    (void)name;
    return 0;
}

char const*
PluginDrive_ScriptPartPath(
    char const* name,
    int part)
{
    (void)name;
    (void)part;
    assert(!"a script of no parts");
    return NULL;
}

void
PluginDrive_ComposeReset(void)
{
    assert(!"a script of no parts");
}

void
PluginDrive_ComposeAppend(
    char const* text,
    int length)
{
    (void)text;
    (void)length;
    assert(!"a script of no parts");
}

char*
PluginDrive_ComposeTake(int* out_length)
{
    (void)out_length;
    assert(!"a script of no parts");
    return NULL;
}
