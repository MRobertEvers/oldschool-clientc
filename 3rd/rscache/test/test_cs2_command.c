/* Command-name contract shared by the CS2 compiler and decompiler. */

#include "cs2/cs2_command.h"
#include "rscache_test.h"
#include "rscache_profile.h"
#include "revisions/revisions.h"

#include <stdio.h>

/*
 * The command signatures each revision's profile fits the table to
 * (RSCache_CS2_CommandApplyProfile). Pinned per profile name, before and after
 * the ladder (`RevisionAtLeastOsrs(.., 241 / 243, unknown = true)`) became a
 * slot of the revision table:
 *
 *   1  OldSchool before 241: 3905/3908/3925 push an int, 3932 two ints;
 *      6522 (mobile_keyboardshowstring) takes (string, int)
 *   2  OldSchool 241, 242: the Grand Exchange values on the long stack
 *      (the generated rows); 6522 still (string, int)
 *   3  OldSchool 243, and every RS2 and dat1 profile (the ladder's "not an
 *      OldSchool revision" answer was its default, the tree's era): longs,
 *      6522 (string, int, int)
 */
static const struct
{
    const char* name;
    int shape;
} k_cs2_command_pins[] = {
    { "lc225", 3 },   { "lc254", 3 },   { "lc245_2", 3 }, { "lc289", 3 },   { "rs377", 3 },
    { "osrs184", 1 }, { "kronos", 1 },  { "osrs184_kronos", 1 },
    { "osrs230", 1 }, { "osrs231", 1 }, { "osrs232", 1 }, { "osrs233", 1 }, { "osrs234", 1 },
    { "osrs235", 1 }, { "osrs236", 1 }, { "osrs237", 1 }, { "osrs238", 1 }, { "osrs239", 1 },
    { "osrs241", 2 }, { "osrs242", 2 }, { "osrs243", 3 },
    { "530", 3 },     { "rs530", 3 },   { "558", 3 },     { "rs558", 3 },   { "634", 3 },
    { "rs634", 3 },   { "void634", 3 }, { "643", 3 },     { "rs643", 3 },   { "rs643_void", 3 },
    { "727", 3 },     { "rs727", 3 },
};

/* The shape the installed table has now, or 0 when it is none of the three. */
static int
cs2_command_shape(void)
{
    const struct RSCache_CS2_CommandInfo* offer = RSCache_CS2_CommandGet(3905);
    const struct RSCache_CS2_CommandInfo* value = RSCache_CS2_CommandGet(3932);
    const struct RSCache_CS2_CommandInfo* kb = RSCache_CS2_CommandGet(6522);
    if( !offer || !value || !kb || offer->def_count != 1 || value->def_count != 2 )
        return 0;
    bool longs = RSCache_CS2_CommandDef(offer, 0) == RSCACHE_CS2_PROTO_LONG;
    bool ints = RSCache_CS2_CommandDef(offer, 0) == RSCACHE_CS2_PROTO_INT &&
                RSCache_CS2_CommandDef(value, 0) == RSCACHE_CS2_PROTO_INT &&
                RSCache_CS2_CommandDef(value, 1) == RSCACHE_CS2_PROTO_INT;
    for( int op = 3905; op <= 3925; op += (op == 3905 ? 3 : 17) )
    {
        const struct RSCache_CS2_CommandInfo* info = RSCache_CS2_CommandGet(op);
        if( !info || info->def_count != 1 ||
            RSCache_CS2_CommandDef(info, 0) != RSCache_CS2_CommandDef(offer, 0) )
            return 0;
    }
    if( kb->arg_count == 2 && ints )
        return 1;
    if( kb->arg_count == 2 && longs )
        return 2;
    if( kb->arg_count == 3 && longs && RSCache_CS2_CommandArg(kb, 2) == RSCACHE_CS2_PROTO_INT )
        return 3;
    return 0;
}

int
main(void)
{
    RSCACHE_TEST_GROUP("canonical names from current VM metadata");
    RSCACHE_CHECK_STR_EQ(RSCache_CS2_CommandName(103), "cc_create_entityoverlay");
    RSCACHE_CHECK_STR_EQ(RSCache_CS2_CommandName(1703), "cc_param");
    RSCACHE_CHECK_STR_EQ(RSCache_CS2_CommandName(7000), "highlight_npc_setup");
    RSCACHE_CHECK_STR_EQ(RSCache_CS2_CommandName(6750), "npc_name");
    RSCACHE_CHECK_STR_EQ(RSCache_CS2_CommandName(6902), "p_routelength");
    RSCACHE_CHECK_STR_EQ(RSCache_CS2_CommandName(7040), "highlight_group_setup");
    RSCACHE_CHECK_STR_EQ(RSCache_CS2_CommandName(8021), "enum_getoutputs");
    RSCACHE_CHECK_STR_EQ(RSCache_CS2_CommandName(8022), "array_create");

    RSCACHE_TEST_GROUP("compiler command lookup");
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("cc_param"), 1703);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("cc_create_entityoverlay"), 103);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("array_create"), 8022);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("cc_getcomponentparam"), 1703);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("CC_GETCOMPONENTPARAM"), 1703);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("highlight_npc_setup"), 7000);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("npc_name"), 6750);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("P_ROUTELENGTH"), 6902);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("highlight_group_setup"), 7040);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("enum_getoutputs"), 8021);
    RSCACHE_CHECK_EQ(
        RSCache_CS2_CommandArg(RSCache_CS2_CommandGet(3113), 1),
        RSCACHE_CS2_PROTO_BOOLEAN);

    RSCACHE_TEST_GROUP("cc_find_param variable signature");
    const struct RSCache_CS2_CommandInfo* find_param = RSCache_CS2_CommandGet(210);
    RSCACHE_CHECK_EQ(find_param->kind, RSCACHE_CS2_CMD_FIND_PARAM);
    RSCACHE_CHECK(find_param->dot_capable);

    RSCACHE_TEST_GROUP("numeric compatibility aliases");
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("_103"), 103);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("_1703"), 1703);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("_7000"), 7000);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("_9999"), -1);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("_1703x"), -1);

    RSCACHE_TEST_GROUP("previous semantic aliases");
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("activeplayer_getroutelength"), 6902);
    RSCACHE_CHECK_EQ(RSCache_CS2_CommandOfName("highlight_opgroup_setup"), 7040);

    RSCACHE_TEST_GROUP("command signatures per revision profile");
    for( size_t i = 0; i < sizeof(k_cs2_command_pins) / sizeof(k_cs2_command_pins[0]); i++ )
    {
        struct RSCache profile;
        RSCACHE_CHECK(RSCache_ProfileByName(k_cs2_command_pins[i].name, &profile));
        RSCache_CS2_CommandApplyProfile(&profile);
        int shape = cs2_command_shape();
        if( shape != k_cs2_command_pins[i].shape )
            printf(
                "  %s: shape %d, pinned %d\n",
                k_cs2_command_pins[i].name,
                shape,
                k_cs2_command_pins[i].shape);
        RSCACHE_CHECK_EQ(shape, k_cs2_command_pins[i].shape);
    }
    /* Applying is idempotent and order-free: back to an older era and forward. */
    {
        struct RSCache old_profile;
        struct RSCache new_profile;
        RSCACHE_CHECK(RSCache_ProfileByName("osrs239", &old_profile));
        RSCACHE_CHECK(RSCache_ProfileByName("osrs243", &new_profile));
        RSCache_CS2_CommandApplyProfile(&new_profile);
        RSCache_CS2_CommandApplyProfile(&old_profile);
        RSCACHE_CHECK_EQ(cs2_command_shape(), 1);
        RSCache_CS2_CommandApplyProfile(&new_profile);
        RSCache_CS2_CommandApplyProfile(&new_profile);
        RSCACHE_CHECK_EQ(cs2_command_shape(), 3);
    }
    RSCache_CS2_CommandClearOverrides();

    return rscache_test_report("test_cs2_command");
}
