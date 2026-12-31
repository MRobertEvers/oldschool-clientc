/* The records of an Old School cache (dat2): a file each, in the group of its kind. */
#include "configs/configs_internal.h"
#include "datatypes/dat2_config_sequence.h"
#include "engine/dat2/dat2_group_cache.h"
#include "engine/torirs_idk_from_rscache.h"
#include "engine/torirs_location_from_rscache.h"
#include "engine/torirs_npctype_from_rscache.h"
#include "engine/torirs_objtype_from_rscache.h"
#include "engine/torirs_spotanimtype_from_rscache.h"

#include <assert.h>

struct RecordBytes
{
    char* bytes;
    int size;
};

/* The cache of groups keeps them: all there are take 14 MB in 243, and it lets none go before
 * 24. */
static struct Dat2Group const*
config_group(
    struct Configs const* c,
    int kind)
{
    struct Dat2Group const* group;

    assert(c->groups);
    group = Dat2GroupCache_Get(c->groups, RSCACHE_DAT2_TABLE_CONFIGS, kind);
    assert(group);
    return group;
}

int
Dat2Records_CountSequences(struct Configs const* c)
{
    struct Dat2Group const* const all = config_group(c, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE);

    return all->file_ids[all->file_count - 1] + 1;
}

bool
Dat2Records_HasRecord(
    struct Configs* c,
    int kind,
    int id)
{
    return Dat2Group_IndexOf(config_group(c, kind), id) >= 0;
}

/* An id that the cache has not is a record that states nothing: it decodes to the defaults. */
static struct RecordBytes
find_record(
    struct Configs* c,
    int kind,
    int id)
{
    static char nothing[1] = { 0 };
    struct Dat2Group const* const group = config_group(c, kind);
    int const at = Dat2Group_IndexOf(group, id);

    assert(id >= 0);
    if( at < 0 )
        return (struct RecordBytes){ nothing, 1 };
    return (struct RecordBytes){ Dat2Group_Member(group, at), Dat2Group_MemberSize(group, at) };
}

struct ToriRS_Npctype*
Dat2Records_Npc(
    struct Configs* c,
    int id)
{
    struct RecordBytes const from = find_record(c, RSCACHE_DAT2_CONFIG_KIND_NPC, id);
    struct RSCache_Dat2ConfigNpc* const decoded = RSCache_Dat2ConfigNpcNewDecodeProfile(
        CacheProvider_Profile(c->provider), from.bytes, from.size);
    struct ToriRS_Npctype* made;

    assert(decoded);
    made = ToriRS_NpctypeFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigNpcFree(decoded);
    return made;
}

struct ToriRS_Objtype*
Dat2Records_Obj(
    struct Configs* c,
    int id)
{
    struct RecordBytes const from = find_record(c, RSCACHE_DAT2_CONFIG_KIND_OBJECT, id);
    struct RSCache_Dat2ConfigObj* const decoded = RSCache_Dat2ConfigObjNewDecodeProfile(
        CacheProvider_Profile(c->provider), from.bytes, from.size);
    struct ToriRS_Objtype* made;

    assert(decoded);
    decoded->_id = id;
    made = ToriRS_ObjtypeFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigObjFree(decoded);
    return made;
}

struct ToriRS_Location*
Dat2Records_Loc(
    struct Configs* c,
    int id)
{
    struct RecordBytes const from = find_record(c, RSCACHE_DAT2_CONFIG_KIND_LOCS, id);
    struct RSCache_Dat2ConfigLoc* const decoded = RSCache_Dat2ConfigLocNewDecodeProfile(
        CacheProvider_Profile(c->provider), from.bytes, from.size);
    struct ToriRS_Location* made;

    assert(decoded);
    decoded->_id = id;
    made = ToriRS_LocationFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigLocFree(decoded);
    return made;
}

struct ToriRS_Spotanimtype*
Dat2Records_Spotanim(
    struct Configs* c,
    int id)
{
    struct RecordBytes const from = find_record(c, RSCACHE_DAT2_CONFIG_KIND_SPOTANIM, id);
    struct RSCache_Dat2ConfigSpotanim* const decoded = RSCache_Dat2ConfigSpotanimNewDecodeProfile(
        CacheProvider_Profile(c->provider), from.bytes, from.size);
    struct ToriRS_Spotanimtype* made;

    assert(decoded);
    made = ToriRS_SpotanimtypeFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigSpotanimFree(decoded);
    return made;
}

struct ToriRS_Idk*
Dat2Records_Idk(
    struct Configs* c,
    int id)
{
    struct RecordBytes const from = find_record(c, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT, id);
    struct RSCache_Dat2ConfigIdk* const decoded =
        RSCache_Dat2ConfigIdkNewDecode(from.bytes, from.size);
    struct ToriRS_Idk* made;

    assert(decoded);
    decoded->_id = id;
    made = ToriRS_IdkFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigIdkFree(decoded);
    return made;
}

struct RSCache_Dat2ConfigSequence*
Dat2Records_Sequence(
    struct Configs* c,
    int id)
{
    struct RecordBytes const from = find_record(c, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, id);

    return RSCache_Dat2ConfigSequenceNewDecodeProfile(
        CacheProvider_Profile(c->provider), from.bytes, from.size);
}
