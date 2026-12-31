/*
 * check-client-revconfig: every boot manifest and launcher profile resolves
 * its client revconfig (docs/PACK_REVCONFIG.md, phase 8).
 *
 *   client_revconfig_check <manifest.ini | profile.ini>...
 *
 * Run from the repository root. A manifest is loaded with the real loader
 * (BootManifest_LoadFile), which refuses the pre-phase-8 keys and file names
 * itself; each file it names (`client_revconfig=`, `client_revconfig_ui=`) must
 * open, and is then read as the client reads it (RevConfigProfile_LoadSources,
 * which aborts on a malformed `[pack]`), the manifest's own [revconfig:...]
 * sections included; a key a section does not read fails the file
 * (RevConfigLoad_UnknownKeys). A profile (a file with a `[profile]`
 * section) is checked through the manifest its `world=` names, plus any
 * `client_revconfig*` key in its `[override:ui:boot]`, resolved against that
 * manifest's directory as the launcher does. With TORIRS_LOW_MEMORY=1 all of it
 * is read as in low memory mode, `[...@lowmemory]` sections too. Prints one line per file and
 * exits non-zero on the first class of fault it finds in any of them.
 */
#include "bootmanifest/bootmanifest.h"
#include "features/features.h"
#include "revconfig/revconfig_profile.h"
#include "revconfig/revconfig_load.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

static void
fail(char const* file, char const* what, char const* path)
{
    fprintf(stderr, "client_revconfig_check: %s: %s %s\n", file, what, path);
    g_failures++;
}

static int
file_exists(char const* path)
{
    FILE* f = fopen(path, "rb");
    if( !f )
        return 0;
    fclose(f);
    return 1;
}

static char*
trim(char* s)
{
    char* end;
    while( *s == ' ' || *s == '\t' )
        s++;
    end = s + strlen(s);
    while( end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n') )
        *--end = '\0';
    return s;
}

/* The manifest's own check; `label` is what the line is printed under. */
static void
check_manifest(char const* label, char const* manifest, char const* ui_override, char const* entry_override)
{
    static struct BootManifest bm; /* large; one at a time */
    struct RevConfigProfile profile;
    char const* ui;
    char const* entry;

    if( BootManifest_LoadFile(&bm, manifest) != 0 )
    {
        fail(label, "manifest does not load:", manifest);
        return;
    }
    ui = ui_override ? ui_override : bm.revconfig_ui;
    entry = entry_override ? entry_override : bm.revconfig_cache;
    if( ui[0] && !file_exists(ui) )
        fail(label, "client_revconfig_ui names a missing file:", ui);
    if( entry[0] && !file_exists(entry) )
        fail(label, "client_revconfig names a missing file:", entry);
    if( (ui[0] && !file_exists(ui)) || (entry[0] && !file_exists(entry)) )
        return;
    RevConfigProfile_Init(&profile);
    {
        /* The manifest's own [revconfig:...] sections too, as the client reads
         * them: a key no section knows is a fault in any of the three. */
        int const unknown_before = RevConfigLoad_UnknownKeys();
        RevConfigProfile_LoadSources(&profile, ui[0] ? ui : NULL, entry[0] ? entry : NULL, manifest);
        if( RevConfigLoad_UnknownKeys() != unknown_before )
            fail(label, "a revconfig source holds a key its section does not read (above):", manifest);
    }
    /* Required of every client revconfig, or of the manifest's own
     * [revconfig:features] where it has none (RevConfigProfile_RequireFeatures). */
    if( profile.features.inv_component_mirror < 0 )
        fail(label, "[features] inv_component_mirror= is not stated for", manifest);
    if( profile.features.rebuild_keys_skip_tutorial_squares < 0 )
        fail(label, "[features] rebuild_keys_skip_tutorial_squares= is not stated for", manifest);
    if( profile.features.wide_ids[0] == '\0' )
        fail(label, "[features] wide_ids= is not stated (`none` or a set) for", manifest);
    if( ToriRS_Features_ActorSpotanimsByName(profile.features.actor_spotanims) ==
        TORIRS_ACTOR_SPOTANIMS_UNSTATED )
        fail(label, "[features] actor_spotanims= is not merged, separate or separate_with_depth for",
            manifest);
    /* These two abort, naming what is missing. */
    RevConfigProfile_RequireMemory(&profile, ui, entry);
    RevConfigProfile_RequireDetail(&profile, ui, entry);
    printf("%s: client_revconfig=%s client_revconfig_ui=%s pack=%s\n",
        label,
        entry[0] ? entry : "(none)",
        ui[0] ? ui : "(none)",
        profile.pack_revconfig[0] ? profile.pack_revconfig : "(none named)");
}

/* A launcher profile: `world=` under [profile] (or a [profile@<os>] variant),
 * relative to the repository root, and [override:ui:boot] revconfig keys,
 * relative to the world manifest's directory. */
static void
check_profile(char const* path)
{
    char line[2048];
    char section[256] = "";
    char world[1024] = "";
    char ui_value[1024] = "";
    char entry_value[1024] = "";
    char ui_path[2048];
    char entry_path[2048];
    char dir[1024];
    char const* slash;
    FILE* f = fopen(path, "rb");

    if( !f )
    {
        fail(path, "cannot open", path);
        return;
    }
    while( fgets(line, sizeof(line), f) )
    {
        char* text = line;
        char* eq;
        char* key;
        char* value;

        if( strchr(text, ';') )
            *strchr(text, ';') = '\0';
        text = trim(text);
        if( text[0] == '\0' || text[0] == '#' )
            continue;
        if( text[0] == '[' )
        {
            snprintf(section, sizeof(section), "%s", text);
            continue;
        }
        eq = strchr(text, '=');
        if( !eq )
            continue;
        *eq = '\0';
        key = trim(text);
        value = trim(eq + 1);
        if( strncmp(section, "[profile", 8) == 0 && strcmp(key, "world") == 0 )
            snprintf(world, sizeof(world), "%s", value);
        else if( strcmp(section, "[override:ui:boot]") == 0 )
        {
            char suggest[512];
            if( strcmp(key, "revconfig_ui") == 0 || strcmp(key, "revconfig_cache") == 0 )
                fail(path, "pre-phase-8 key in [override:ui:boot]:", key);
            else if( strcmp(key, "client_revconfig_ui") == 0 )
            {
                if( !BootManifest_ClientRevconfigName(value, 1, suggest, sizeof(suggest)) )
                    fail(path, "not a client revconfig name, now", suggest);
                snprintf(ui_value, sizeof(ui_value), "%s", value);
            }
            else if( strcmp(key, "client_revconfig") == 0 )
            {
                if( !BootManifest_ClientRevconfigName(value, 0, suggest, sizeof(suggest)) )
                    fail(path, "not a client revconfig name, now", suggest);
                snprintf(entry_value, sizeof(entry_value), "%s", value);
            }
        }
    }
    fclose(f);
    if( !world[0] )
    {
        fail(path, "names no world=", "");
        return;
    }
    if( !file_exists(world) )
    {
        fail(path, "world= names a missing manifest:", world);
        return;
    }
    slash = strrchr(world, '/');
    snprintf(dir, sizeof(dir), "%.*s", slash ? (int)(slash - world) : 1, slash ? world : ".");
    snprintf(ui_path, sizeof(ui_path), "%s%s%s", ui_value[0] == '/' ? "" : dir,
        ui_value[0] == '/' ? "" : "/", ui_value);
    snprintf(entry_path, sizeof(entry_path), "%s%s%s", entry_value[0] == '/' ? "" : dir,
        entry_value[0] == '/' ? "" : "/", entry_value);
    check_manifest(path, world, ui_value[0] ? ui_path : NULL, entry_value[0] ? entry_path : NULL);
}

static int
is_profile(char const* path)
{
    char line[1024];
    int found = 0;
    FILE* f = fopen(path, "rb");
    if( !f )
        return 0;
    while( !found && fgets(line, sizeof(line), f) )
        found = strncmp(trim(line), "[profile]", 9) == 0;
    fclose(f);
    return found;
}

int
main(int argc, char** argv)
{
    int checked = 0;
    for( int i = 1; i < argc; i++ )
    {
        if( is_profile(argv[i]) )
            check_profile(argv[i]);
        else
            check_manifest(argv[i], argv[i], NULL, NULL);
        checked++;
    }
    printf("client_revconfig_check: %d files, %d faults\n", checked, g_failures);
    return g_failures ? 1 : 0;
}
