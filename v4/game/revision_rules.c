#include "game/revision_rules.h"

#include "revconfig/revconfig.h"
#include "revconfig/revconfig_profile.h"
#include "revision/revision.h"

/* v3 keeps npcs' bodies in a cache of their own, and that is what the key says. Scene has one bound
 * for all that it keeps: bodies, icons, sprites, animations, sounds. */
#define SCENE_BYTES_PER_NPC_BYTE 4

struct CacheLimits
RevisionRules_CacheLimits(struct RevConfigProfile const* profile)
{
    struct RevConfigMemoryItem const* const said = &profile->memory;

    return (struct CacheLimits){
        .models = said->cache_models,
        .sprites = said->cache_sprites,
        .map_squares = said->cache_map_squares,
        .locs = said->cache_locs,
        .scene_bytes = (size_t)said->cache_npc_bodies_kb * 1024 * SCENE_BYTES_PER_NPC_BYTE,
    };
}

struct GameWorldRules
RevisionRules_MakeWorldRules(struct ToriRS_FeatureTable const* features)
{
    return (struct GameWorldRules){
        .still_decor_blocks = features->ground_decor_blocks_inactive != 0,
        .nearest_tile_rule = features->ground_click_nearest_model,
        .route_search_size = features->route_window_tiles,
        .features = features,
    };
}

struct SessionServer
RevisionRules_MakeSessionServer(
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
    .prefixes = { "wave:", "scroll:" }, .effects = { OVERLAY_EFFECT_WAVE, OVERLAY_EFFECT_SCROLL }, \
    .count = 2, .sentence_ends = ".!"

/* Text effects of public chat: two in revisions 225 to 254, five in 289 and 377. */
struct ChatRules2004 const*
RevisionRules_GetChatRules2004(int revision)
{
    static struct ChatRules2004 const k_225 = {
        TWO_CHAT_EFFECTS,
        .first_moderator_rank = 2,
        .word_filter = WORD_FILTER_REV_225,
    };
    static struct ChatRules2004 const k_245 = {
        TWO_CHAT_EFFECTS,
        .first_moderator_rank = 1,
        .word_filter = WORD_FILTER_REV_245,
    };
    static struct ChatRules2004 const k_254 = {
        TWO_CHAT_EFFECTS,
        .first_moderator_rank = 1,
        .word_filter = WORD_FILTER_REV_254,
    };
    static struct ChatRules2004 const k_289 = {
        .prefixes = { "wave:",             "wave2:", "shake:",             "scroll:", "slide:"             },
        .effects = { OVERLAY_EFFECT_WAVE,
                     OVERLAY_EFFECT_WAVE2,           OVERLAY_EFFECT_SHAKE,
                     OVERLAY_EFFECT_SCROLL,                                           OVERLAY_EFFECT_SLIDE },
        .count = 5,
        .sentence_ends = ".!?",
        .first_moderator_rank = 1,
        .word_filter = WORD_FILTER_REV_289,
    };

    return revision <= 225 ? &k_225 : revision <= 245 ? &k_245 : revision <= 254 ? &k_254 : &k_289;
}
