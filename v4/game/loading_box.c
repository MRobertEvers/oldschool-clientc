#include "game/loading_box.h"

#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "render/torirs_frame.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw_font.h"

#include <assert.h>
#include <string.h>

/* The real client's: deob Statics.method6189, and osclient 242.3 for a phone. */
enum
{
    MAX_TEXT_WIDTH = 250,
    TEXT_LINE_HEIGHT = 13,
    TEXT_PADDING = 4,
    CORNER_DISTANCE = 6, /* of the canvas */
    BLACK = 0x000000,
    WHITE = 0xffffff
};

static char*
get_loading_box_text(struct GameCore const* core)
{
    if( !core->cs2 || !core->cs2->client.show_loading_messages )
        return NULL;
    if( core->connection_lost )
        return "Connection lost<br>Please wait - attempting to reestablish";
    return GameCore_NeedsMapLoadingBox(core) ? "Loading - please wait." : NULL;
}

bool
GameCore_NeedsLoadingBox(struct GameCore const* core)
{
    return get_loading_box_text(core) != NULL;
}

/* Beside what a phone's glass cannot show, else in the corner of the game's view. */
static void
set_box_position(
    struct GameCore const* core,
    struct UITreeEmitDesc* box)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;

    if( core->phone.mobile )
    {
        struct RS_CS2Host const* const host = core->cs2;

        box->x = RS_CS2Host_SafeAreaInset(host, 0, core->config.canvas_width);
        box->y = RS_CS2Host_SafeAreaInset(host, 1, core->config.canvas_height);
        return;
    }
    box->x = view->x + 2 > CORNER_DISTANCE ? view->x + 2 : CORNER_DISTANCE;
    box->y = view->y + 2 > CORNER_DISTANCE ? view->y + 2 : CORNER_DISTANCE;
}

void
GameCore_PaintLoadingBox(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;
    struct UITreeEmitBuffer* const list = &core->loading_box.list;
    char* const words = get_loading_box_text(core);
    int const name = Revision_FindFont(core->revision, "p12");
    SceneId const id = words && name >= 0 ? GameCore_LoadFont(core, name) : 0;
    union SceneData const* const font = id ? Scene_GetAsset(core->scene, id) : NULL;
    int const count = picture->interface_list ? picture->interface_list->count : 0;
    struct UITreeEmitDesc* const kept = list->cmds;
    struct UITreeEmitDesc* entry;
    int const cap = list->cap;

    core->loading_box.shown = false;
    if( !words )
        return;
    core->picture_dirty = true; /* its font may come, and the box goes by itself */
    if( !font || !picture->interface_list )
        return;
    *list = *picture->interface_list;
    list->cmds = kept;
    list->cap = cap;
    if( cap < count + 3 )
    {
        list->cap = count + 64;
        list->cmds = ToriMem_Realloc(ToriMem_Ui(), kept, (size_t)list->cap * sizeof(*list->cmds));
        assert(list->cmds);
    }
    memcpy(list->cmds, picture->interface_list->cmds, (size_t)count * sizeof(*list->cmds));
    entry = list->cmds + count;
    entry[0] = (struct UITreeEmitDesc){
        .kind = UITREE_EMIT_RECT,
        .node_index = -1,
        .component_id = -1,
        .w = ToriDraw2D_WrapMaxLineWidth(font->font, words, MAX_TEXT_WIDTH) + 2 * TEXT_PADDING,
        .h = ToriDraw2D_WrapLineCount(font->font, words, MAX_TEXT_WIDTH) * TEXT_LINE_HEIGHT +
             2 * TEXT_PADDING,
        .clip = { .w = core->config.canvas_width, .h = core->config.canvas_height },
        .color = BLACK,
        .filled = 1,
    };
    set_box_position(core, &entry[0]);
    entry[1] = entry[0];
    entry[1].color = WHITE;
    entry[1].filled = 0;
    entry[2] = entry[1];
    entry[2].kind = UITREE_EMIT_TEXT;
    entry[2].font_id = id;
    entry[2].text = words;
    entry[2].text_center = 1;
    entry[2].text_y_align = 1;
    list->count = count + 3;
    ToriRS_FrameSetEmitBuffer(&picture->v3_frame, list);
    core->loading_box.shown = true;
}

void
GameCore_FreeLoadingBox(struct GameCore* core)
{
    ToriMem_Free(ToriMem_Ui(), core->loading_box.list.cmds);
    core->loading_box.list.cmds = NULL;
}
