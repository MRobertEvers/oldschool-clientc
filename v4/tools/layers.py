"""The layers of v4: who may call whom. check_v4.py reads it for the includes, dependencies.py for what is called."""

# The layers, from below. A module may call those in a lower layer, and none beside or above it. GameCore (game/) is over
# all of them and coordinates; the platform is over GameCore.
# One a line: several people change this list at once.
LAYERS = (
    (
        "timing",
        "camera",
        "device",
        "canvas",
        "picture",
        "phone",
        "text",
        "worker",
        "revision",
        "compare",
    ),
    (
        "scheduler",
        "configs",
        "session",
        "mapmaking",
    ),
    (
        "world",
        "playerdata",
        "settings",
        "scene",
        "modelbuilder",
        "scripts",
        "conditions",
        "plugindrawing",
    ),
    (
        "interface",
        "actors",
        "chat",
        "gameframe",
        "painter",
        "worldbuilder",
        "sound",
        "minimap",
        "overlays",
        "worldmap",
        "sailing",
        "maploading",
        "title",
        "settingspickers",
        "recipes",
        "plugins",
        "pluginobjects",
        "pluginwindow",
    ),
    # These ask several of the layer below: what is under the pointer, the interface and the painter; what a plugin reads,
    # the interface and the world.
    (
        "duelisteners",
        "pluginsnapshots",
        "pointer",
    ),
)
MAY = {}
for i, layer in enumerate(LAYERS):
    MAY.update((module, tuple(sum(LAYERS[:i], ()))) for module in layer)

# What the platform uses of v4: these headers and what they declare, and no other. With the reason, one a line. A header
# is here if the platform is the other side of what is in it; what a module could merely answer, GameCore is asked.
PLATFORM_HEADERS = {
    # GameCore, and what it is handed at its start.
    "game/game_core.h": "the main loop",
    "game/game_config.h": "the command line and the manifest, made for GameCore_New",
    "game/game_host.h": "the queues and the clock, made for GameCore_New",
    "game/platform_features.h": "what this platform has",
    "game/game_snapshot.h": "what the agent port answers",
    "game/protocol_table.h": "which transport the protocol of the manifest goes over",
    # What crosses between the two as data.
    "game/picture.h": "what it draws",
    "picture/deck_place.h": "where a boat's deck is drawn: what stands on one is moved there as it is drawn",
    "pluginwindow/plugin_window.h": "what it draws beside the game, and what was done there",
    "scene/commands.h": "the queues of the renderer and the mixer: it makes them, and takes the commands out",
    "scheduler/io_queue.h": "the queue of requests",
    # The revision is loaded by the platform, before there is a game (README, rule 8).
    "revision/revision.h": "loaded before the game",
    # The background thread is the platform's, and its table has a row for each kind of work.
    "worker/kinds.h": "the numbers of the kinds, and what each is given",
    "worker/vertex_maker.h": "its renderers' makers of vertices, for whoever makes a zone",
    "mapmaking/world_kind.h": "the row of the kind that makes a map",
}
MAY["platform"] = tuple(sorted({header.split("/")[0] for header in PLATFORM_HEADERS}))
