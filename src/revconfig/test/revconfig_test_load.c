#include "test_harness.h"
#include "revconfig_load.h"

#include <stdlib.h>
#include <string.h>

static uint32_t
count_kind(
    struct RevConfigBuffer const* buf,
    enum RevConfigFieldKind kind)
{
    uint32_t n = 0;
    for( uint32_t i = 0; i < buf->field_count; i++ )
    {
        if( buf->fields[i].kind == kind )
            n++;
    }
    return n;
}

void
test_load(void)
{
    printf("TEST: load\n");

    struct RevConfigBuffer* fields = revconfig_buffer_new(128);
    TEST_ASSERT(fields != NULL, "alloc");

    revconfig_load_fields_from_ini_bytes(NULL, 0, fields);
    TEST_ASSERT(fields->field_count == 0, "null data no-op");

    revconfig_load_fields_from_ini_bytes((const uint8_t*)"", 0, fields);
    TEST_ASSERT(fields->field_count == 0, "empty size no-op");

    static char const ini[] =
        "[sprite:invback]\n"
        "table=configs\n"
        "archive=media\n"
        "filename=invback.dat\n"
        "format=pix8\n"
        "\n"
        "[component:compass]\n"
        "type=compass\n"
        "sprite=compass\n"
        "w=33\n"
        "h=33\n"
        "\n"
        "[component:world]\n"
        "type=world\n"
        "hotkey=select_tab\n"
        "hotkey=another_effect\n"
        "\n"
        "[hotkey:f4]\n"
        "c=world\n"
        "e=select_tab\n"
        "\n"
        "[layout:fixed]\n"
        "n=compass_slot\n"
        "c=compass\n"
        "x=10\n"
        "y=20\n"
        "w=40\n"
        "h=40\n"
        "=\n"
        "n=child\n"
        "c=compass\n"
        "p=compass_slot\n"
        "left=1\n"
        "safe_area=os:bottom\n"
        "safe_area_margin=8\n"
        "\n"
        "[inv:backpack]\n"
        "item=bronze_dagger\n"
        "item=coins\n"
        "\n"
        /* The two nameless sections. The header has no ':' at all, so this is
         * also the regression test for the old parser dropping such a header
         * and applying its keys to whatever section came before. */
        "[features]\n"
        "era=lostcity\n"
        "mover=cycle\n"
        "\n"
        "[camera]\n"
        "zoom_closest=240\n"
        "zoom_furthest=2160\n"
        "controls=mmb,arrow_keys\n"
        "wheel_step=60\n";

    revconfig_load_fields_from_ini_bytes((const uint8_t*)ini, (uint32_t)strlen(ini), fields);

    /* A nameless section with a platform tag: `[camera@mobile]` is the same
     * `[camera]` on a touch build and skipped whole elsewhere. The tag is
     * read through TORIRS_REVCONFIG_PLATFORM so the test can be both. */
    {
        static const char mobile_ini[] =
            "[camera]\n"
            "rest=600\n"
            "\n"
            "[camera@mobile]\n"
            "zoom_closest=60\n";
        struct RevConfigBuffer* mobile = revconfig_buffer_new(128);
        struct RevConfigBuffer* desktop = revconfig_buffer_new(128);
        setenv("TORIRS_REVCONFIG_PLATFORM", "mobile", 1);
        revconfig_load_fields_from_ini_bytes(
            (const uint8_t*)mobile_ini, (uint32_t)strlen(mobile_ini), mobile);
        setenv("TORIRS_REVCONFIG_PLATFORM", "desktop", 1);
        revconfig_load_fields_from_ini_bytes(
            (const uint8_t*)mobile_ini, (uint32_t)strlen(mobile_ini), desktop);
        unsetenv("TORIRS_REVCONFIG_PLATFORM");
        TEST_ASSERT(count_kind(mobile, RCFIELD_CAMERA_REST) == 1, "mobile: base rest kept");
        TEST_ASSERT(
            count_kind(mobile, RCFIELD_CAMERA_ZOOM_CLOSEST) == 1, "mobile: [camera@mobile] applied");
        TEST_ASSERT(count_kind(desktop, RCFIELD_CAMERA_REST) == 1, "desktop: base rest kept");
        TEST_ASSERT(
            count_kind(desktop, RCFIELD_CAMERA_ZOOM_CLOSEST) == 0,
            "desktop: [camera@mobile] skipped whole");
        revconfig_buffer_free(mobile);
        revconfig_buffer_free(desktop);
    }

    TEST_ASSERT(count_kind(fields, RCFIELD_ITEMTYPE) >= 4, "item types");
    TEST_ASSERT(count_kind(fields, RCFIELD_ITEMDONE) >= 4, "item dones");
    TEST_ASSERT(count_kind(fields, RCFIELD_UICOMPONENT_WIDTH) == 1, "component w");
    TEST_ASSERT(count_kind(fields, RCFIELD_UILAYOUT_WIDTH) == 1, "layout w");
    TEST_ASSERT(count_kind(fields, RCFIELD_UILAYOUT_GROUP) >= 2, "layout group re-emit");
    TEST_ASSERT(count_kind(fields, RCFIELD_INV_ITEM) == 2, "inv items");
    /* Repeated component key, and `c=` disambiguated by section: it must land
     * as a hotkey component here, not as a layout component. */
    TEST_ASSERT(count_kind(fields, RCFIELD_UICOMPONENT_HOTKEY) == 2, "hotkey= repeats");
    TEST_ASSERT(count_kind(fields, RCFIELD_HOTKEY_COMPONENT) == 1, "hotkey c=");
    TEST_ASSERT(count_kind(fields, RCFIELD_HOTKEY_EFFECT) == 1, "hotkey e=");
    TEST_ASSERT(count_kind(fields, RCFIELD_UILAYOUT_COMPONENT) == 2, "layout c= unaffected");

    /* Trailing ITEMDONE always present */
    TEST_ASSERT(
        fields->fields[fields->field_count - 1].kind == RCFIELD_ITEMDONE, "trailing ITEMDONE");

    struct RevConfigItemBuffer* items = revconfig_item_buffer_new(16);
    revconfig_items_build(fields, items);

    int sprites = 0, components = 0, layouts = 0, invs = 0;
    for( uint32_t i = 0; i < items->item_count; i++ )
    {
        switch( items->items[i].kind )
        {
        case RCITEM_CACHE_SPRITE:
            sprites++;
            TEST_ASSERT(strcmp(items->items[i].u.cache.name, "invback") == 0, "sprite name");
            break;
        case RCITEM_UICOMPONENT:
            components++;
            if( strcmp(items->items[i].u.uicomponent.name, "compass") == 0 )
                TEST_ASSERT(items->items[i].u.uicomponent.width == 33, "component w value");
            break;
        case RCITEM_UILAYOUT:
            layouts++;
            /* The row that asked to dodge the soft keyboard, and the one that
             * did not: an edge nobody named must stay unnamed, or every panel
             * in every profile starts moving on a phone. */
            if( strcmp(items->items[i].u.uilayout.name, "child") == 0 )
            {
                TEST_ASSERT(
                    items->items[i].u.uilayout.safe_area_source ==
                        REVCONFIG_SAFE_AREA_SOURCE_OS,
                    "safe_area area is os");
                TEST_ASSERT(
                    items->items[i].u.uilayout.safe_area_flags ==
                        REVCONFIG_SAFE_AREA_FLAG_BOTTOM,
                    "safe_area edge is bottom");
                TEST_ASSERT(
                    items->items[i].u.uilayout.safe_area_margin == 8, "safe_area_margin");
            }
            else
            {
                TEST_ASSERT(
                    items->items[i].u.uilayout.safe_area_source ==
                        REVCONFIG_SAFE_AREA_SOURCE_NONE,
                    "safe_area unstated");
            }
            break;
        case RCITEM_INV:
            invs++;
            TEST_ASSERT(items->items[i].u.inv.item_count == 2, "inv count");
            break;
        default:
            break;
        }
    }

    TEST_ASSERT(sprites == 1, "one sprite");
    TEST_ASSERT(components == 2, "two components");
    TEST_ASSERT(layouts == 2, "two layouts from bare =");
    TEST_ASSERT(invs == 1, "one inv");

    {
        struct RevConfigItem const* features = NULL;
        struct RevConfigItem const* camera = NULL;
        for( uint32_t i = 0; i < items->item_count; i++ )
        {
            if( items->items[i].kind == RCITEM_FEATURES )
                features = &items->items[i];
            else if( items->items[i].kind == RCITEM_CAMERA )
                camera = &items->items[i];
        }
        TEST_ASSERT(features != NULL, "[features] section parsed");
        TEST_ASSERT(strcmp(features->u.features.era, "lostcity") == 0, "features era");
        TEST_ASSERT(strcmp(features->u.features.mover, "cycle") == 0, "features mover");
        TEST_ASSERT(camera != NULL, "[camera] section parsed");
        TEST_ASSERT(
            camera->u.camera.wheel == REVCONFIG_CAMERA_WHEEL_LIVE, "camera clamped");
        TEST_ASSERT(camera->u.camera.zoom_closest == 240, "camera band near end");
        TEST_ASSERT(camera->u.camera.zoom_furthest == 2160, "camera band far end");
        TEST_ASSERT(
            camera->u.camera.controls ==
                (REVCONFIG_CAMERA_CONTROL_MMB | REVCONFIG_CAMERA_CONTROL_ARROW_KEYS),
            "camera controls both");
        TEST_ASSERT(camera->u.camera.has_wheel_step == 1, "camera wheel step stated");
        TEST_ASSERT(camera->u.camera.wheel_step == 60, "camera wheel step");
    }

    struct RevConfigItem const* first_layout = NULL;
    struct RevConfigItem const* second_layout = NULL;
    for( uint32_t i = 0; i < items->item_count; i++ )
    {
        if( items->items[i].kind != RCITEM_UILAYOUT )
            continue;
        if( !first_layout )
            first_layout = &items->items[i];
        else
            second_layout = &items->items[i];
    }
    TEST_ASSERT(first_layout && second_layout, "both layouts");
    TEST_ASSERT(strcmp(first_layout->u.uilayout.layout_group, "fixed") == 0, "group");
    TEST_ASSERT(strcmp(first_layout->u.uilayout.name, "compass_slot") == 0, "n=");
    TEST_ASSERT(first_layout->u.uilayout.width == 40, "layout size override");
    TEST_ASSERT(strcmp(second_layout->u.uilayout.parent, "compass_slot") == 0, "p=");

    revconfig_buffer_free(fields);
    revconfig_item_buffer_free(items);

    /* `[logout]` is torirsserver's (ToriRSServer_LogoutClocksLoad): the client
     * takes nothing from it -- no item, no field, no "has no key" line -- and
     * the section after it loads as usual. */
    {
        static char const server_ini[] = "[logout]\n"
                                         "no_connection_ticks=500\n"
                                         "no_response_ticks=500\n"
                                         "\n"
                                         "[frame]\n"
                                         "cap_fps=50\n";
        struct RevConfigBuffer* server_fields = revconfig_buffer_new(16);

        TEST_ASSERT(server_fields != NULL, "alloc");
        revconfig_load_fields_from_ini_bytes(
            (const uint8_t*)server_ini, (uint32_t)(sizeof(server_ini) - 1), server_fields);
        TEST_ASSERT(count_kind(server_fields, RCFIELD_ITEMTYPE) == 1, "[logout] makes no item");
        for( uint32_t i = 0; i < server_fields->field_count; i++ )
            TEST_ASSERT(strcmp(server_fields->fields[i].value, "500") != 0, "[logout] keys are not fields");
        for( uint32_t i = 0; i < server_fields->field_count; i++ )
            if( server_fields->fields[i].kind == RCFIELD_ITEMTYPE )
                TEST_ASSERT(strcmp(server_fields->fields[i].value, "frame") == 0,
                            "the one item is the section after [logout]");
        TEST_ASSERT(count_kind(server_fields, RCFIELD_FRAME_CAP_FPS) == 1, "and keeps its key");
        revconfig_buffer_free(server_fields);
    }

    /* `key = value` is `key=value`: the reader keeps the spaces either side of
     * the '=', and the loader trims them, so a spaced key is the key and its
     * value is the value -- never the unknown key "painter_draw_distance ". */
    {
        static char const spaced_ini[] = "[features]\n"
                                         "painter_draw_distance = 40\n"
                                         "\tera\t=\tosrs  \n";
        struct RevConfigBuffer* spaced = revconfig_buffer_new(16);
        int const before = RevConfigLoad_UnknownKeys();
        int saw_distance = 0;
        int saw_era = 0;

        TEST_ASSERT(spaced != NULL, "alloc");
        revconfig_load_fields_from_ini_bytes(
            (const uint8_t*)spaced_ini, (uint32_t)(sizeof(spaced_ini) - 1), spaced);
        for( uint32_t i = 0; i < spaced->field_count; i++ )
        {
            if( spaced->fields[i].kind == RCFIELD_FEATURES_PAINTER_DRAW_DISTANCE )
                saw_distance = strcmp(spaced->fields[i].value, "40") == 0;
            if( spaced->fields[i].kind == RCFIELD_FEATURES_ERA )
                saw_era = strcmp(spaced->fields[i].value, "osrs") == 0;
        }
        TEST_ASSERT(saw_distance, "a spaced key reads as the key, its value trimmed");
        TEST_ASSERT(saw_era, "tabs and trailing spaces around a value are trimmed too");
        TEST_ASSERT(RevConfigLoad_UnknownKeys() == before, "and neither is an unknown key");
        revconfig_buffer_free(spaced);
    }

    /* A key its section does not read is counted (and said, with its line),
     * in a fixed-vocabulary section and in the generic dispatch alike. */
    {
        static char const unknown_ini[] = "[features]\n"
                                          "paintr_draw_distance=40\n"
                                          "[component:x]\n"
                                          "type=cross\n"
                                          "widht=3\n"
                                          "[memory]\n"
                                          "heap=1\n";
        struct RevConfigBuffer* unknown = revconfig_buffer_new(16);
        int const before = RevConfigLoad_UnknownKeys();

        TEST_ASSERT(unknown != NULL, "alloc");
        revconfig_load_fields_from_ini_bytes(
            (const uint8_t*)unknown_ini, (uint32_t)(sizeof(unknown_ini) - 1), unknown);
        TEST_ASSERT(RevConfigLoad_UnknownKeys() - before == 3,
                    "a misspelt [features], [component] and [memory] key are each counted");
        revconfig_buffer_free(unknown);
    }

    /* So is a section whose tag there is not: it would be skipped on every
     * machine, in every mode. */
    {
        static char const tagged_ini[] = "\n\n\n\n\n\n\n\n\n\n[camera@lowmem]\n"
                                         "rest=700\n"
                                         "[camera@desktop]\n"
                                         "rest=600\n";
        struct RevConfigBuffer* tagged = revconfig_buffer_new(16);
        int const before = RevConfigLoad_UnknownKeys();

        setenv("TORIRS_REVCONFIG_PLATFORM", "desktop", 1);
        revconfig_load_fields_from_ini_bytes(
            (const uint8_t*)tagged_ini, (uint32_t)(sizeof(tagged_ini) - 1), tagged);
        unsetenv("TORIRS_REVCONFIG_PLATFORM");
        TEST_ASSERT(RevConfigLoad_UnknownKeys() - before == 1, "an unknown tag is counted");
        TEST_ASSERT(count_kind(tagged, RCFIELD_CAMERA_REST) == 1, "and its section skipped");
        revconfig_buffer_free(tagged);
    }
}
