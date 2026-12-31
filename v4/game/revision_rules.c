#include "game/revision_rules.h"

#include "revconfig/revconfig.h"
#include "revconfig/revconfig_profile.h"
#include "revision/revision.h"

struct CacheLimits
RevisionRules_CacheLimits(struct RevConfigProfile const* profile)
{
    struct RevConfigMemoryItem const* const said = &profile->memory;

    return (struct CacheLimits){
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
        .near_ground = features->ground_click_nearest_model,
        .route_window = features->route_window_tiles,
        .features = features,
    };
}

struct SessionServer
RevisionRules_Server(
    struct Revision const* r,
    struct GameProtoRevTable const* protocol)
{
    struct BootManifest const* const said = &r->manifest;

    return (struct SessionServer){
        .rev = protocol,
        .pack = r->pack,
        .host = said->host,
        .port = said->port,
        .key_exponent = said->rsa_exp,
        .key_modulus = said->rsa_mod,
    };
}

/* 225 to 254 have two; 289 and 377 have five. Of those between them nothing is known here. */
/* 225 to 254 */
#define TWO_CHAT_EFFECTS                                                                           \
    .words = { "wave:", "scroll:" }, .shown = { OVERLAY_WAVES, OVERLAY_SCROLLS }, .count = 2,      \
    .sentence_ends = ".!"

struct OldChatRules const*
RevisionRules_OldChat(int revision)
{
    static struct OldChatRules const k_225 = {
        TWO_CHAT_EFFECTS,
        .first_moderator_rank = 2,
        .word_filter = WORD_FILTER_REV_225,
    };
    static struct OldChatRules const k_245 = {
        TWO_CHAT_EFFECTS,
        .first_moderator_rank = 1,
        .word_filter = WORD_FILTER_REV_245,
    };
    static struct OldChatRules const k_254 = {
        TWO_CHAT_EFFECTS,
        .first_moderator_rank = 1,
        .word_filter = WORD_FILTER_REV_254,
    };
    static struct OldChatRules const k_289 = {
        .words = { "wave:",       "wave2:", "shake:",       "scroll:", "slide:"       },
        .shown = { OVERLAY_WAVES,
                  OVERLAY_WAVES_BOTH_WAYS,  OVERLAY_SHAKES,
                  OVERLAY_SCROLLS,                                     OVERLAY_SLIDES },
        .count = 5,
        .sentence_ends = ".!?",
        .first_moderator_rank = 1,
        .word_filter = WORD_FILTER_REV_289,
    };

    return revision <= 225 ? &k_225 : revision <= 245 ? &k_245 : revision <= 254 ? &k_254 : &k_289;
}
