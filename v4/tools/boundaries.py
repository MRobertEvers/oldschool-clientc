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
    "actors": r"game/rs_entity_apply game/rs_chat_text\.h game/rs_social\.h net/rev/gameproto_revisions\.h net/rev/packets/pkt_player_appearance world/entity_npc",
    # v3's two cameras, the server's and the player's, and the way from a point to an eye behind it.
    "camera": r"render/cam_script\.h render/world_camera_orbit\.h render/world_picture_camera\.h render/torirs_viewport_projection\.h render/torirs_world_projection\.h",
    # v3's rules, which are functions in a header and know no window.
    "canvas": r"platform/client_scale\.h",
    # v3's host of them writes the results into the nodes.
    "conditions": r"cs1vm/ game/rs_cs1_host ui/uitree\.h ui/uitree_host\.h",
    # What is said, and v3's view of it, which v3's walk over the tree draws.
    "chat": r"game/rs_chat\.h ui/chat_line\.h input/torirs_input\.h input/torirs_keymap\.h",
    "device": r"input/ cmd/ perf/frame_clock",
    # What RevConfig says of the nodes, and v3's tree, into which they go.
    "gameframe": r"engine/uitree_builder/uitree_builder_manifest\.h input/torirs_keymap\.h ui/",
    "interface": r"ui/ engine/uitree_from_component engine/torirs_component cs1vm/cs1_opcode\.h game/rs_clientcode\.h game/rs_session_info\.h game/rs_social\.h",
    # v3's structs for what the player has.
    "playerdata": r"game/rs_attack_option\.h game/rs_interaction_mode\.h game/rs_loot_store\.h game/rs_player_ops\.h game/rs_player_stats\.h game/rs_social\.h game/rs_ui_slots\.h inv/ net/rev/revpacket\.h varc/ varp/",
    # Zones, ids and numbers.
    "maploading": r"",
    # v3's builder of a world, which nobody else needs.
    "mapmaking": r"engine/world_builder/ task/ world/ game/rs_loc_tasks",
    "minimap": r"ui/minimap_view render/minimap_bake game/rs_minimap_state world/map/minimap",
    "overlays": r"ui/uitree_entity_overlay game/rs_hint_arrow game/rs_healthbar game/rs_overhead_speech",
    # It reads the World while it paints: the one exception of rule 1.
    "painter": r"painters/ render/world_picture_camera game/sailing_paint_order world/world\.h world/map/heightmap engine/world_builder/world_paint",
    # Its rules of a touch screen, which are plain data.
    "phone": r"cmd/cmdbus\.h platform/text_input_gate\.h platform/device_caps\.h ui/uitree_ink\.h ui/torirs_chrome_inkwell\.h",
    # The struct in which v3's op code has the values, the numbers of its requests, and the rows of the file.
    "settings": r"game/rs_cs2_host\.h game/rs_prefs\.h game/rs_save_debounce cs2vm2/cs2vm2_host\.h features/features\.h",
    # v3's two windows, which are handed what the scripts' host has written down of a row.
    "settingspickers": r"input/torirs_input\.h ui/ game/rs_cs2_host\.h",
    # v3's host of the scripts: its tables of listeners, and its marks of what has changed.
    "duelisteners": r"game/cs2_call\.h game/cs2_records game/cs2_transmit game/rs_clientop\.h game/rs_cs2_host\.h",
    # Numbers.
    "picture": r"",
    # Letters.
    "text": r"",
    "plugins": r"plugin/ game/rs_save_debounce ui/uitree_entity_overlay render/torirs_render\.h",
    # v3's entries of what is drawn over the interface, and its projection of a point.
    "plugindrawing": r"ui/uitree_entity_overlay render/panel_overlay_stage render/torirs_polygon render/torirs_world_projection plugin/torirs_plugin_host\.h",
    # v3's tables of what plugins have made.
    "pluginobjects": r"plugin/plugin_geometry\.h engine/torirs_types\.h",
    # v3's panel, in which a page is made, and the chrome toolkit that it is made of.
    "pluginwindow": r"plugin/ sideapp/side_app\.h input/torirs_input\.h perf/frame_clock revconfig/revconfig\.h render/panel_overlay_stage render/redraw_request render/torirs_frame ui/",
    # The contract with plugins, and v3's records that are copied into its words.
    "pluginsnapshots": r"plugin/torirs_plugin_(host|types|contract|api)\.h ui/ engine/uitree_scene_bridge\.h engine/torirs_types\.h cfgstore/ world/world_seq_table game/rs_cs2_host\.h game/rs_entity_overlay\.h game/rs_loot_store\.h game/rs_player_stats\.h inv/inv_manager\.h game/rs_hint_arrow\.h game/rs_highlight\.h game/rs_instance_grid\.h game/rs_shown_tiles\.h net/jbase37\.h render/torirs_pick\.h world/",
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
    # The types of the cache, and what the server said of an npc, a player or an item.
    "recipes": r"engine/torirs_types\.h features/features\.h net/rev/packets/pkt_player_appearance\.h world/entity_npc\.h world/entity_objstack\.h",
    # Its form, and a tree of components of its own, which it is handed built.
    "title": r"game/rs_title\.h ui/uitree\.h ui/uitree_host ui/uitree_interact ui/uitree_layout ui/uitree_role",
    "worker": r"task/",
    # v3's World asks the table of the revision's rules itself: it is handed on, and not read.
    "world": r"world/ features/features\.h engine/world_builder/world_ask game/rs_entity_sync game/rs_instance_grid\.h game/rs_loc_tasks game/rs_scene_frame",
    # What it builds is a World.
    "worldbuilder": r"engine/world_builder/ task/task_parcel world/ game/rs_loc_tasks",
    "worldmap": r"game/rs_worldmap_view ui/uitree_worldmap_tile",
}

# FAULTS THAT ARE THERE, found on 2026-12-30: (module, header). Each is to go. Nothing is ever added: who needs a new one has
# the boundary in the wrong place.
OWED = {(module, header) for module, headers in {
}.items() for header in headers.split()}

# What a module only reads: it names these structs of another module with `const`, so that the compiler refuses a write.
# What the module wants to remember of them it keeps in a state of its own.
READ_ONLY = {
    "painter": r"World|GameWorld|Looks|EntityModel|WorldEntity_\w+|Wevs?|Worldview",
}

# WHO MAY CALL v3's FUNCTIONS OF THE WORLD. World is changed and asked by the functions of v4/world/ alone. Besides it:
# actors runs v3's rules of the info packets on it, painter reads it (READ_ONLY), worldbuilder and mapmaking make a new
# World before World has it, compare reads both clients. All others, and GameCore above all, are refused.
WORLD_CALLERS = ("world", "actors", "painter", "worldbuilder", "mapmaking", "compare")
WORLD_CALL = r"\b((?:World_|WorldEntity_|RS_Entity|collision_map_|heightmap_|Wevs?_|WorldviewRegistry_|WorldSet_)[A-Za-z]\w*)\s*\("
# These have no state and are given all that they need. One a line, with what it works out. Nothing that reads or writes a
# World is ever added here: World gets a function for it.
WORLD_CALCULATIONS = {
    "World_LocShapeToLayer": "which of the four layers of a tile a loc of this shape is in",
    "World_NpcRecolourAll": "the one colour for all of an npc, from an override that World handed out",
    "World_NpcOverrideRecolour": "a colour of that override, or the type's",
    "World_NpcOverrideRetexture": "a texture of that override, or the type's",
    "World_PickSetReset": "empties a list of the pointer's, which v3 has given World's name",
    "World_PickSetAdd": "adds a row to that list",
    "Wev_ParentFromDeck": "turns a point by a deck's box",
}
# What World has inside is not read past its functions either; its entity models (GameWorld.entity_models) and its
# cycle are public.
WORLD_INSIDE = r"\b(?:world|w)->(root|views|boats|sync|set|view|route|pending|hidden_locs|last_entity_id)\b"
# Files that hand the whole of it to a function of v3 which wants that (GameWorld_GetV3World), and to which.
V3_WORLD_USERS = {
    "game/changes.c": "v3's rules of the server's packets (RS_ServerState_Apply)",
    "game/menu.c": "v3's menu (RS_Minimenu_Build)",
    "game/world_changes.c": "v3's builder, which goes on in the installed World; the digest of the comparison",
    "pointer/pick.c": "v3's picking (ToriRS_PickHitsClassifyViews)",
}

# WHO MAY CALL v3's FUNCTIONS OF THE COMPONENT TREE. The components of the interface are asked and changed by the functions of
# v4/interface/ alone. All others are refused, GameCore above all, but for these: with what they may call, and why.
TREE_CALL = r"\b(UITree_[A-Za-z]\w*)\s*\("
TREE_CALLERS = {
    "interface": (r".*", "they are its own"),
    "title": (r".*", "its components are a tree of its own, no node of which is the interface's"),
    "compare": (r".*", "it reads both clients"),
    # They are beside the interface or below it, so they cannot call it: GameCore hands them the tree.
    "gameframe": (r"UITree_(Push|RoleFind|StringSetC|HotkeyEffectFromName|CompHotkeyEffects)",
                  "it builds the nodes of 2004's frame into a new tree, before the interface has them"),
    "conditions": (r"UITree_Comp(Scripts|ScriptsCount|ScriptsLengths|Cs1Active|Cs1Values)",
                   "it reads the conditions of a node, and the results that v3's host writes into the node"),
    "revision": (r"UITree_RoleTableFree", "it owns the table of names, which is no tree"),
    # The walk keeps its state in the pointer's struct UIInteraction, and gives the clicks and drags in one struct. With it
    # in interface/, that module would need two more files of v3, and the function would only pass on eight arguments.
    "pointer": (r"UITree_(InteractFrame|InteractConsumePendingDragPickup|ResolveClickHook)",
                "v3's walk over what is under the pointer, which it runs"),
}
# Files that hand the whole tree to a function of v3 which wants that, or to a module of TREE_CALLERS (Interface_GetTree). What
# is in it nobody else reads.
V3_TREE_USERS = {
    "game/game_digest.c": "the digest of the comparison",
    "game/gameframe_changes.c": "gameframe/, which builds the frame into it",
    "game/menu.c": "v3's menu (RS_Minimenu_Build)",
    "game/player_models_on_interface.c": "v3's animation of the models in components",
    "game/scripts_changes.c": "v3's host of the scripts; conditions/",
    "game/settings_pickers.c": "v3's two windows (UISettingsPickers_...), which measure with it",
    "pointer/pointer.c": "v3's walk (UITree_InteractFrame)",
}

# WHAT THE PLAYER HAS SET of the client lies in v3's struct for its script operations. settings/ alone reads and writes those
# fields; v3's functions for them, and for their file, nobody calls.
SETTINGS_FIELD = r"(?<!manifest)->\s*(game_options|device_options|volume_(?:music|sounds|area_sounds)|audio_settings_dirty|brightness_dirty|(?:default_)?window_mode(?:_\w+)?|client_layout_\w+|client_scale_dirty|renderer_(?:active|available|refused|default|launch_flagged|picked|page_request)|settings_(?:action|colour|number)_\w+)\b"
SETTINGS_CALL = r"\b(RS_CS2Host_(?:GetOption|SetOption|Option\w+|UiScale\w+|FrameRateCapFps|SetRendererStatus|RendererRequest|TakeAudioSettings|SyncAudioVarp|TakeSettings\w+|Settings\w+)|RS_Prefs_\w+)\s*\("
# These hand v3's structs in or out, each in one place.
SETTINGS_FOR_V3 = {
    "Settings_ConnectToScripts": "game/scripts_changes.c",
    "Settings_GetSavedRows": "game/settings_changes.c",  # v3's two Tasks, which read and write the file
}

# WHAT THE PLAYER HAS is changed and asked by the functions of v4/playerdata/. GameCore calls none of v3's for it, but for
# these: they have no state, or it is not the player's.
PLAYER_DATA_CALL = r"\b((?:VarPManager_|VarCManager_|InvManager_|RS_PlayerStats_|RS_Social_|RS_PlayerOps_|RS_InteractionMode_|RS_AttackOption_|LootStore_)[A-Za-z]\w*)\s*\("
PLAYER_DATA_CALCULATIONS = {
    "RS_Social_DisplayName": "a name as the client of 2004 shows it",
    "RS_Social_SameName": "whether two spellings are one name",
    "InvManager_Init": "title_requests.c: v3's builder of the title insists on inventories, and is given none",
    "InvManager_Free": "the same",
}
# Files that hand v3's structs of it to functions of v3 that write into them (PlayerData_GetV3Data), and to which.
V3_PLAYER_DATA_USERS = {
    "game/changes.c": "v3's rules of the server's packets (RS_ServerState_Apply)",
    "game/scripts_changes.c": "v3's host of the scripts, and the conditions of 2004",
    "game/startup_dat1.c": "v3's loader of what the varps are",
    "game/startup_dat2.c": "the same",
    "game/menu.c": "v3's menu (RS_Minimenu_Build)",
}
