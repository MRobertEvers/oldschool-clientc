#include "game/revision_rules.h"

#include "revconfig/revconfig.h"
#include "revconfig/revconfig_profile.h"
#include "revision/revision.h"

struct ConfigsKeep
RevisionRules_ConfigsKeep(struct RevConfigProfile const* profile)
{
    struct RevConfigMemoryItem const* const said = &profile->memory;

    return (struct ConfigsKeep){
        .models = said->cache_models,
        .sprites = said->cache_sprites,
        .map_squares = said->cache_map_squares,
        .locs = said->cache_locs,
    };
}

struct GameWorldRules
RevisionRules_World(struct ToriRS_FeatureTable const* features)
{
    return (struct GameWorldRules){
        .still_decor_blocks = features->ground_decor_blocks_inactive != 0,
        .route_window = features->route_window_tiles,
    };
}

struct SessionServer
RevisionRules_Server(struct Revision const* r)
{
    struct BootManifest const* const said = &r->manifest;

    return (struct SessionServer){
        .rev = r->protocol,
        .client_version = said->client_version,
        .host = said->host,
        .port = said->port,
        .key_exponent = said->rsa_exp,
        .key_modulus = said->rsa_mod,
    };
}
