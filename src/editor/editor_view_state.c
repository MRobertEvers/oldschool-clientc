/*
 * The shared view state: its wire form, its level/roof rule, and the link
 * that is its one writer path. editor_view_state.h has the contract.
 */

#include "editor/editor_view_state.h"

#include "editor/editor.h"
#include "torirsmaped/torirs_maped_view.h"

#include <assert.h>
#include <string.h>

_Static_assert(
    (int)EDITOR_VIEW_STATE_VALUES <= (int)TORIRSMAPED_STATE_VALUES_MAX,
    "the view state is one state field");

void
EditorViewState_Default(struct EditorViewState* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
    out->footprint_x0 = 1;
    out->footprint_x1 = 0;
    out->level_mode = EDITOR_VIEW_LEVEL_ALL;
    out->roof_mode = EDITOR_VIEW_ROOF_SHOWN;
    out->layers = EDITOR_VIEW_STATE_LAYER_DEFAULT;
    out->follow = 1;
}

void
EditorViewState_Encode(
    const struct EditorViewState* state,
    int32_t writer,
    int32_t* out_values)
{
    assert(state);
    assert(out_values);
    out_values[EDITOR_VIEW_STATE_V_VERSION] = EDITOR_VIEW_STATE_VERSION;
    out_values[EDITOR_VIEW_STATE_V_FOCUS_X] = state->focus_x;
    out_values[EDITOR_VIEW_STATE_V_FOCUS_Z] = state->focus_z;
    out_values[EDITOR_VIEW_STATE_V_FOOT_X0] = state->footprint_x0;
    out_values[EDITOR_VIEW_STATE_V_FOOT_Z0] = state->footprint_z0;
    out_values[EDITOR_VIEW_STATE_V_FOOT_X1] = state->footprint_x1;
    out_values[EDITOR_VIEW_STATE_V_FOOT_Z1] = state->footprint_z1;
    out_values[EDITOR_VIEW_STATE_V_ACTIVE_LEVEL] = state->active_level;
    out_values[EDITOR_VIEW_STATE_V_LEVEL_MODE] = state->level_mode;
    out_values[EDITOR_VIEW_STATE_V_ROOF_MODE] = state->roof_mode;
    out_values[EDITOR_VIEW_STATE_V_LAYERS] = (int32_t)state->layers;
    out_values[EDITOR_VIEW_STATE_V_FOLLOW] = state->follow;
    out_values[EDITOR_VIEW_STATE_V_WRITER] = writer;
}

int
EditorViewState_Decode(
    const int32_t* values,
    int count,
    struct EditorViewState* out,
    int32_t* out_writer)
{
    struct EditorViewState s;

    assert(out);
    if( !values || count < EDITOR_VIEW_STATE_VALUES )
        return 0;
    if( values[EDITOR_VIEW_STATE_V_VERSION] != EDITOR_VIEW_STATE_VERSION )
        return 0;
    s.focus_x = values[EDITOR_VIEW_STATE_V_FOCUS_X];
    s.focus_z = values[EDITOR_VIEW_STATE_V_FOCUS_Z];
    s.footprint_x0 = values[EDITOR_VIEW_STATE_V_FOOT_X0];
    s.footprint_z0 = values[EDITOR_VIEW_STATE_V_FOOT_Z0];
    s.footprint_x1 = values[EDITOR_VIEW_STATE_V_FOOT_X1];
    s.footprint_z1 = values[EDITOR_VIEW_STATE_V_FOOT_Z1];
    s.active_level = values[EDITOR_VIEW_STATE_V_ACTIVE_LEVEL];
    s.level_mode = values[EDITOR_VIEW_STATE_V_LEVEL_MODE];
    s.roof_mode = values[EDITOR_VIEW_STATE_V_ROOF_MODE];
    s.layers = (uint32_t)values[EDITOR_VIEW_STATE_V_LAYERS];
    s.follow = values[EDITOR_VIEW_STATE_V_FOLLOW];
    if( s.focus_x < 0 || s.focus_x > 16383 || s.focus_z < 0 || s.focus_z > 16383 )
        return 0;
    if( s.active_level < 0 || s.active_level > 3 )
        return 0;
    if( s.level_mode < 0 || s.level_mode >= EDITOR_VIEW_LEVEL_MODE_COUNT )
        return 0;
    if( s.roof_mode < 0 || s.roof_mode >= EDITOR_VIEW_ROOF_MODE_COUNT )
        return 0;
    if( (s.layers & ~(uint32_t)EDITOR_VIEW_STATE_LAYER_KNOWN) != 0 )
        return 0;
    if( s.follow != 0 && s.follow != 1 )
        return 0;
    *out = s;
    if( out_writer )
        *out_writer = values[EDITOR_VIEW_STATE_V_WRITER];
    return 1;
}

int
EditorViewState_Equal(
    const struct EditorViewState* a,
    const struct EditorViewState* b)
{
    assert(a);
    assert(b);
    return a->focus_x == b->focus_x && a->focus_z == b->focus_z && a->footprint_x0 == b->footprint_x0
           && a->footprint_z0 == b->footprint_z0 && a->footprint_x1 == b->footprint_x1
           && a->footprint_z1 == b->footprint_z1 && a->active_level == b->active_level
           && a->level_mode == b->level_mode && a->roof_mode == b->roof_mode && a->layers == b->layers
           && a->follow == b->follow;
}

static int
same_but_focus(
    const struct EditorViewState* a,
    const struct EditorViewState* b)
{
    return a->active_level == b->active_level && a->level_mode == b->level_mode && a->roof_mode == b->roof_mode
           && a->layers == b->layers && a->follow == b->follow;
}

int
EditorViewState_RoofTop(
    const struct EditorViewState* state,
    int game_top)
{
    assert(state);
    assert(game_top >= 0 && game_top <= 3);
    /* LEVEL_AS_IN_GAME is the game's view as a whole: its roof rule applies
     * whatever the roof mode says. */
    if( state->level_mode == EDITOR_VIEW_LEVEL_AS_IN_GAME || state->roof_mode == EDITOR_VIEW_ROOF_AS_IN_GAME )
        return game_top;
    if( state->roof_mode == EDITOR_VIEW_ROOF_HIDDEN_ABOVE )
        return state->active_level;
    return 3;
}

uint8_t
EditorViewState_LevelMask(
    const struct EditorViewState* state,
    int game_top)
{
    int const active = state->active_level;
    int top;
    uint8_t mask;

    assert(state);
    assert(active >= 0 && active <= 3);
    switch( state->level_mode )
    {
    case EDITOR_VIEW_LEVEL_ACTIVE_ONLY:
        mask = (uint8_t)(1u << active);
        break;
    case EDITOR_VIEW_LEVEL_ACTIVE_AND_BELOW:
        mask = (uint8_t)((1u << (active + 1)) - 1);
        break;
    default:
        mask = 0xF;
        break;
    }
    top = EditorViewState_RoofTop(state, game_top);
    /* The cap never removes the active plane: a roof over the focus tile on
     * level 1 still leaves level 1 to edit. */
    if( top < active )
        top = active;
    mask &= (uint8_t)((1u << (top + 1)) - 1);
    assert(mask != 0);
    return mask;
}

static const char* const k_level_mode_names[EDITOR_VIEW_LEVEL_MODE_COUNT] = {
    "all", "active_only", "active_and_below", "as_in_game",
};
static const char* const k_roof_mode_names[EDITOR_VIEW_ROOF_MODE_COUNT] = {
    "shown", "hidden_above", "as_in_game",
};
static const char* const k_layer_names[EDITOR_VIEW_STATE_LAYER_COUNT] = {
    "terrain", "locs", "npcs", "objs", "collision", "tile_grid", "chunk_grid", "coll_walk_walls",
    "coll_walk_locs", "coll_walk_floor", "coll_proj_walls", "coll_proj_locs", "coll_sight", "coll_tile_flags",
    "halted_zones", "waiting_changes", "coll_xray",
};

const char*
EditorViewState_LevelModeName(int mode)
{
    return mode >= 0 && mode < EDITOR_VIEW_LEVEL_MODE_COUNT ? k_level_mode_names[mode] : "";
}

const char*
EditorViewState_RoofModeName(int mode)
{
    return mode >= 0 && mode < EDITOR_VIEW_ROOF_MODE_COUNT ? k_roof_mode_names[mode] : "";
}

const char*
EditorViewState_LayerName(int index)
{
    return index >= 0 && index < EDITOR_VIEW_STATE_LAYER_COUNT ? k_layer_names[index] : "";
}

uint32_t
EditorViewState_LayerByName(const char* name)
{
    if( !name )
        return 0;
    for( int i = 0; i < EDITOR_VIEW_STATE_LAYER_COUNT; i++ )
        if( strcmp(name, k_layer_names[i]) == 0 )
            return 1u << i;
    return 0;
}

int
EditorViewState_LevelModeByName(const char* name)
{
    if( !name )
        return -1;
    for( int i = 0; i < EDITOR_VIEW_LEVEL_MODE_COUNT; i++ )
        if( strcmp(name, k_level_mode_names[i]) == 0 )
            return i;
    return -1;
}

int
EditorViewState_RoofModeByName(const char* name)
{
    if( !name )
        return -1;
    for( int i = 0; i < EDITOR_VIEW_ROOF_MODE_COUNT; i++ )
        if( strcmp(name, k_roof_mode_names[i]) == 0 )
            return i;
    return -1;
}

/* ---- the link ------------------------------------------------------------ */

void
EditorViewStateLink_Init(
    struct EditorViewStateLink* link,
    uint32_t seed)
{
    assert(link);
    memset(link, 0, sizeof(*link));
    link->initialised = 1;
    EditorViewState_Default(&link->state);
    link->grouped = 1;
    /* Any nonzero number that differs between windows; 0 is kept for "no
     * writer" so a hand-made field is never mistaken for an echo. */
    seed = seed * 2654435761u + 0x9e3779b9u;
    link->token = (int32_t)(seed & 0x7fffffff);
    if( link->token == 0 )
        link->token = 1;
}

int
EditorViewStateLink_Set(
    struct EditorViewStateLink* link,
    const struct EditorViewState* next)
{
    assert(link);
    assert(link->initialised);
    assert(next);
    assert(next->active_level >= 0 && next->active_level <= 3);
    assert(next->level_mode >= 0 && next->level_mode < EDITOR_VIEW_LEVEL_MODE_COUNT);
    assert(next->roof_mode >= 0 && next->roof_mode < EDITOR_VIEW_ROOF_MODE_COUNT);
    assert((next->layers & ~(uint32_t)EDITOR_VIEW_STATE_LAYER_KNOWN) == 0);

    if( EditorViewState_Equal(&link->state, next) )
        return 0;
    if( same_but_focus(&link->state, next) )
        link->dirty_focus = 1;
    else
        link->dirty_now = 1;
    link->state = *next;
    link->serial++;
    return 1;
}

int
EditorViewStateLink_Tick(
    struct EditorViewStateLink* link,
    struct Editor* editor,
    int64_t now_ms)
{
    int32_t values[EDITOR_VIEW_STATE_VALUES];

    assert(link);
    assert(link->initialised);
    assert(editor);

    if( !link->grouped )
    {
        /* Out of the group, nothing goes out; what changed is this window's. */
        link->dirty_now = 0;
        link->dirty_focus = 0;
        return 0;
    }
    if( !link->dirty_now && !link->dirty_focus )
        return 0;
    if( !link->dirty_now && now_ms - link->published_ms < EDITOR_VIEW_STATE_FOCUS_MS )
        return 0;
    EditorViewState_Encode(&link->state, link->token, values);
    if( !Editor_StateSet(editor, TORIRSMAPED_STATE_VIEW_STATE, values, EDITOR_VIEW_STATE_VALUES) )
        return 0;
    link->dirty_now = 0;
    link->dirty_focus = 0;
    link->published_ms = now_ms;
    link->publishes++;
    return 1;
}

int
EditorViewStateLink_OnFact(
    struct EditorViewStateLink* link,
    uint32_t key,
    const int32_t* values,
    int count)
{
    struct EditorViewState heard;
    int32_t writer = 0;

    assert(link);
    assert(link->initialised);
    if( key != TORIRSMAPED_STATE_VIEW_STATE )
        return 0;
    if( !EditorViewState_Decode(values, count, &heard, &writer) )
        return 1;
    link->group_state = heard;
    link->group_state_valid = 1;
    if( !link->grouped || writer == link->token )
        return 1;
    if( !EditorViewState_Equal(&link->state, &heard) )
    {
        link->state = heard;
        link->serial++;
    }
    link->adopted++;
    return 1;
}

void
EditorViewStateLink_SetGrouped(
    struct EditorViewStateLink* link,
    int grouped)
{
    assert(link);
    assert(link->initialised);
    grouped = grouped ? 1 : 0;
    if( link->grouped == grouped )
        return;
    link->grouped = grouped;
    if( !grouped )
        return;
    if( link->group_state_valid && !EditorViewState_Equal(&link->state, &link->group_state) )
    {
        link->state = link->group_state;
        link->serial++;
    }
    else
        link->dirty_now = 1;
}
