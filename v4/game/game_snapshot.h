#ifndef V4_GAME_GAME_SNAPSHOT_H
#define V4_GAME_GAME_SNAPSHOT_H

/*
 * What a player could read off the screen, as data: for a program that plays the client from
 * outside (platform/agent_port.h). It is read between two frames and changes nothing.
 */
#include <stdbool.h>
#include <stdint.h>

struct GameCore;

enum
{
    SNAPSHOT_OPTIONS = 5,
    SNAPSHOT_COMPONENT_OPTIONS = 10,
    SNAPSHOT_DIALOGUE_ROWS = 5,
    SNAPSHOT_CHAT_LINES = 100,
    SNAPSHOT_MENU_ROWS = 128,
    SNAPSHOT_SKILLS = 25
};

/* The lists that cost something are made only if they are asked for. */
enum SnapshotList
{
    SNAPSHOT_NPCS = 1 << 0,
    SNAPSHOT_PLAYERS = 1 << 1,
    SNAPSHOT_LOCS = 1 << 2,         /* those with an option */
    SNAPSHOT_GROUND_ITEMS = 1 << 3, /* what lies on the ground */
    SNAPSHOT_COMPONENTS = 1 << 4    /* that can be seen */
};

struct SnapshotQuestion
{
    unsigned lists;      /* enum SnapshotList */
    int component_group; /* of SNAPSHOT_COMPONENTS only this interface's. -1: all */
    /* Where a tile is on the canvas: SnapshotTile. */
    bool wants_tile;
    int tile_x; /* absolute */
    int tile_z;
    int tile_height; /* so far over its ground, in fine units: a tile is 128 */
    int varp;        /* -1: none is asked for */
    int varbit;
};

struct SnapshotRect
{
    int x;
    int y;
    int width;
    int height;
};

struct SnapshotEntity
{
    int slot;  /* the server's number of an npc or a player; else -1 */
    int type;  /* an npc's, a loc's or an obj's; else -1 */
    int count; /* of an item */
    char name[64];
    int x; /* absolute */
    int z;
    int level;
    int width; /* in tiles: a loc's, as it stands */
    int depth;
    int shape;      /* of a loc; else -1 */
    int animation;  /* the action that it plays. -1: none */
    bool on_screen; /* the middle of it is in the 3D view, */
    bool covered;   /* but under something of the interface */
    int screen_x;
    int screen_y;
    int health; /* its bar: so much of `max_health`. -1: none was shown */
    int max_health;
    char options[SNAPSHOT_OPTIONS][32];
};

struct SnapshotComponent
{
    int component; /* interface << 16 | its place there. That a script made: the one it lies in */
    int child;     /* that a script made: its number there; else -1 */
    int kind;      /* enum UITreeComponentType */
    struct SnapshotRect rect;
    bool scrolled_out; /* of the list that it lies in: nothing of it is seen */
    int obj;           /* -1: none */
    int count;
    char text[256];
    char options[SNAPSHOT_COMPONENT_OPTIONS][64];
};

struct SnapshotMenuRow
{
    char text[128];
    struct SnapshotRect rect;
};

struct SnapshotChatLine
{
    int serial;
    int type;
    char sender[64];
    char text[512];
};

struct GameSnapshot
{
    char const* screen; /* "boot", "title", "connecting", "game" */
    bool in_game;
    bool connected; /* the link is there: it is false while it is taken up again */
    int width;      /* of the canvas, in which all places are */
    int height;
    int server_ticks;
    bool map_is_loading;

    bool has_player;
    char player_name[64];
    int player_x; /* where the server has them */
    int player_z;
    int player_level;
    bool player_is_idle;
    int player_animation;
    int walks_to_x; /* where they are, if they do not walk */
    int walks_to_z;
    int run_energy; /* percent */
    int camera_yaw; /* 0..2047 */
    int camera_pitch;
    int skill_level[SNAPSHOT_SKILLS]; /* as it is now, */
    int skill_base[SNAPSHOT_SKILLS];  /* and without what was eaten or lost */
    int skill_xp[SNAPSHOT_SKILLS];

    bool menu_is_open;
    struct SnapshotRect menu_rect;
    struct SnapshotMenuRow* menu_rows; /* from the lowest */
    int menu_row_count;
    char armed[128]; /* "Use X with": what the next click is for. "": nothing */
    char hover[128]; /* what a click of the left button does where the pointer is. "": nothing */

    struct SnapshotChatLine* chat; /* the newest first */
    int chat_count;

    char const* page_kind; /* of dialogue: "npc", "player", "mesbox", "objbox". NULL: none */
    char page_speaker[128];
    char page_text[1024];
    char page_continue[128];
    char options_title[128];
    char options[SNAPSHOT_DIALOGUE_ROWS][256];
    int option_count; /* 0: there is nothing to choose */

    struct SnapshotEntity* entities; /* npcs, players, locs, items: one of these lists at a time */
    int entity_count;
    int entity_capacity;
    struct SnapshotComponent* components;
    int component_count;
    int component_capacity;

    bool tile_is_loaded; /* the tile that was asked for */
    bool tile_is_in_view;
    bool tile_is_covered;
    int tile_screen_x;
    int tile_screen_y;
    int varp_value;
    int varbit_value;
};

/* `question`: one of the lists of entities at a time. */
void
GameCore_TakeSnapshot(
    struct GameCore* core,
    struct SnapshotQuestion const* question,
    struct GameSnapshot* out);
void
GameSnapshot_Free(struct GameSnapshot* snapshot); /* what it holds. NULL is fine */

#endif
