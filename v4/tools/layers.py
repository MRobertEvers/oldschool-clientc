"""The layers of v4: who may call whom. check_v4.py reads it for the includes, dependencies.py for what is called."""

# The layers, from below. A module may call those in a lower layer, and none beside or above it. GameCore (game/) is over
# all of them and coordinates; the platform is over GameCore.
# One a line: several people change this list at once.
LAYERS = (
    (
        "timing",
        "device",
        "canvas",
        "phone",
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
        "scene",
        "bodies",
        "scripts",
        "conditions",
    ),
    (
        "interface",
        "actors",
        "chat",
        "frame",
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
        "plugins",
        "pluginpage",
    ),
    # What is under the pointer both the interface and the painter are asked: so it is over them.
    (
        "pointer",
    ),
)
MAY = {}
for i, layer in enumerate(LAYERS):
    MAY.update((module, tuple(sum(LAYERS[:i], ()))) for module in layer)
MAY["platform"] = ("game", "scene", "plugins", "pluginpage", "worker", "revision", "mapmaking")
