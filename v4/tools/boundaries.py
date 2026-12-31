"""Which parts of v3 each module may name. check_v4.py reads it.

v4 is built from v3's parts, so a module has some of them inside: Camera has v3's CamScript. Those are its OWN. Whatever
else it names, by an #include or by a `struct X;`, belongs to another module or to nobody here, and is a fault:
what it needs of that is handed to it by GameCore, in a struct of the module's own or as plain values.

GameCore (game/) knows every module and may name all of v3 but what is the platform's. platform/, compare/ and
revision/ (RevConfig is its own) are not listed either.
"""

# For all: memory, printing, and the plain data that everything here is made of.
SHARED = r"""mem/ telemetry/ log/ toridraw rscache task/asyncio\.h torirs_viewport_letterbox\.h
engine/torirs_types\.h engine/cache_provider\.h ui/uitree_emit\.h"""

OWN = {
    # v3's rules of PLAYER_INFO and NPC_INFO, and what these ask of the look and the chat in it.
    "actors": r"game/rs_entity_apply game/rs_server_state game/rs_social\.h net/rev/gameproto_revisions\.h net/rev/packets/pkt_player_appearance world/entity_npc",
    # v3's rules, which are functions in a header and know no window.
    "canvas": r"platform/client_scale\.h",
    # v3's host of them writes the results into the nodes.
    "conditions": r"cs1vm/ game/rs_cs1_host ui/uitree\.h",
    # What is said, and v3's view of it, which v3's walk over the tree draws.
    "chat": r"game/rs_chat\.h input/torirs_input\.h input/torirs_keymap\.h",
    "device": r"input/ cmd/ perf/frame_clock",
    # What RevConfig says of the nodes, and v3's tree, into which they go.
    "frame": r"engine/uitree_builder/uitree_builder_manifest\.h input/torirs_keymap\.h ui/",
    "interface": r"ui/ engine/uitree_from_component engine/torirs_component cs1vm/cs1_opcode\.h game/rs_clientcode\.h game/rs_session_info\.h game/rs_social\.h",
    # Zones, ids and numbers.
    "maploading": r"",
    # v3's builder of a world, which nobody else needs.
    "mapmaking": r"engine/world_builder/ task/ world/ game/rs_loc_tasks",
    "minimap": r"ui/minimap_view render/minimap_bake game/rs_minimap_state world/map/minimap",
    "overlays": r"ui/uitree_entity_overlay game/rs_hint_arrow game/rs_healthbar",
    # It reads the World while it paints: the one exception of rule 1.
    "painter": r"painters/ render/world_picture_camera game/sailing_paint_order world/world\.h world/map/heightmap engine/world_builder/world_paint",
    # Its rules of a touch screen, which are plain data.
    "phone": r"cmd/cmdbus\.h platform/text_input_gate\.h platform/device_caps\.h ui/uitree_ink\.h ui/torirs_chrome_inkwell\.h",
    # v3's two windows, which are handed what the scripts' host has written down of a row.
    "settingspickers": r"input/torirs_input\.h ui/ game/rs_cs2_host\.h",
    "plugins": r"plugin/ game/rs_save_debounce ui/uitree_entity_overlay render/panel_overlay_stage render/torirs_polygon",
    # v3's panel, in which a page is made, and the chrome toolkit that it is made of.
    "pluginpage": r"plugin/ sideapp/side_app\.h input/torirs_input\.h perf/frame_clock revconfig/revconfig\.h render/panel_overlay_stage render/redraw_request render/torirs_frame ui/",
    # v3's walk over the tree, and what it keeps of a hand: the interface hands over its tree for that.
    "pointer": r"ui/ input/torirs_input\.h game/rs_clientop\.h game/rs_minimenu_build\.h game/rs_cs2_host\.h revconfig/revconfig\.h render/torirs_pick\.h render/torirs_render\.h painters/painters\.h world/world_pickset\.h world/entity_scenery\.h world/world\.h world/wev\.h ui/minimap_view\.h game/rs_minimap_state\.h",
    # It runs the queue of reads.
    "scheduler": r"task/ platform/platform_worker_thread io/io_door io/io_item",
    "scripts": r"cs2vm2/ game/cs2_call",
    # v3's network, which takes its bytes as records of the bus (ToriRS_Network_HandleCmd), and the login's messages. Of
    # the revisions only what a table is: GameCore finds it (game/protocol_table.h) and hands it over.
    "session": r"net/net\.h net/net_out\.h net/net_link_watch\.h net/session_end\.h net/isaac\.h net/login/login_osrs_messages\.h net/login/login_os1_messages\.h net/login/login_lc_messages\.h net/login/login_vtable\.h net/rev/gameproto_revisions\.h net/rev/revpacket\.h cmd/cmdbus\.h game/rs_session_info\.h game/rs_server_tick\.h",
    "sound": r"audio/ game/rs_soundscape game/rs_old_music",
    "timing": r"perf/frame_clock",
    # Its form, and a tree of components of its own, which it is handed built.
    "title": r"game/rs_title\.h ui/uitree\.h ui/uitree_host ui/uitree_interact ui/uitree_layout",
    "worker": r"task/",
    # v3's World asks the table of the revision's rules itself: it is handed on, and not read.
    "world": r"world/ features/features\.h engine/world_builder/world_ask game/rs_entity_sync game/rs_loc_tasks game/rs_scene_frame",
    # What it builds is a World.
    "worldbuilder": r"engine/world_builder/ task/task_parcel world/ game/rs_loc_tasks",
    "worldmap": r"game/rs_worldmap_view ui/uitree_worldmap_tile",
}

# FAULTS THAT ARE THERE, found on 2026-12-30: (module, header). Each is to go. Nothing is ever added: who needs a new one has
# the boundary in the wrong place.
OWED = {(module, header) for module, headers in {
}.items() for header in headers.split()}
