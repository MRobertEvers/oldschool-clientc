#!/usr/bin/env python3
"""The module map of what runs sealed tasks, and its proof (make -C src check-task-modules).

For each module of src/task, and those its kinds and its worker are made of,
from the row that declares it:
  includes  its files include only what the row lists;
  links     its test links with those modules and src/mem alone, so a hidden
            dependency is an unresolved symbol; a module that needs libraries to
            run is held to a list of symbol prefixes instead;
  statics   its objects hold no mutable data;
  test      its test passes.

  task_modules.py <src>              check, one line a module
  task_modules.py <src> --graph      print the map
  task_modules.py <src> --self-test  break a throwaway copy three ways; each
                                     must be caught
"""
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tempfile

MEM = "mem/torirs_mem.h"
SDK = ["ToriMem_", "TaskParcel_", "TaskLayout_"]

# name: (files, modules it may use, other headers it may include)
MODULES = {
    "ready": (["task_ready"], [], []),
    "step": (["task_step"], [], []),
    "parcel": (["task_parcel"], [], [MEM]),
    "flat": (["task_flat"], ["parcel"], []),
    "idmap": (["task_idmap"], [], [MEM]),
    "port": (["task_port"], ["parcel"], [MEM]),
    "clock": (["task_clock"], [], []),
    "wire": (["task_wire"], [], [MEM]),
    "archive": (["task_archive"], ["idmap", "port"], [MEM]),
    "sealed": (["task_sealed"], ["port", "step"], []),
    "loop": (["task_loop"], ["archive", "idmap", "port", "ready", "sealed"], [MEM]),
    "desk": (["task_desk"], ["idmap", "port"], [MEM]),
    "dispatch": (["task_dispatch"], ["idmap", "port", "sealed"], [MEM]),
    "store": (["task_store"], ["idmap", "port"], [MEM]),
    "carrier": (["task_carrier"], ["port"], []),
    "hub": (["task_hub"], ["carrier", "desk", "dispatch", "loop", "store"], []),
    "profile": (["kinds/task_cache_profile"], [], []),
}
# Modules that need libraries to run: the symbols they may reach.
# name: (files, modules, other headers, symbol prefixes)
BOUND = {
    # A loop's records. The worker's half runs the client's loaders, which are
    # tasks that await sealed tasks: it has a TaskWorkers of its own, with no worker
    # behind it, so the two know each other when they are linked.
    "library": (
        ["src:library/cache_library", "src:library/cache_library_words", "src:library/cache_library_internal",
         "src:library/cache_library_client", "src:library/cache_library_absent"],
        ["port", "profile"],
        [MEM, "task/asyncio.h", "engine/asset_requests.h", "engine/cache_provider.h", "engine/dat2/dat2_tasks.h",
         "engine/world_builder/world_gather.h", "platform/platform_io.h", "platform/platform_worker_io.h",
         "toridraw_animation.h", "toridraw_scene.h"],
        SDK + ["CacheLibrary", "TaskPort_", "CacheProvider_", "Assets_", "CreateTask_", "WorldGatherOut_", "ToriRS_",
               "Task_", "PlatformX_IO_MapKeyPersist", "RSCache_MapLocsEncrypted", "ToriPlatform_Store", "ToriDraw_SceneAnimationGet", "snprintf"],
    ),
    # A window's builder and its two kinds. What a kind reads of the cache it is
    # given; it reaches no task, no file and no App.
    "world": (
        ["kinds/task_world", "kinds/task_world_absent", "src:engine/world_builder/world_maker"],
        ["sealed", "library"],
        [MEM, "engine/asset_requests.h", "engine/cache_provider.h", "engine/torirs_lowmem.h",
         "engine/world_builder/world_builder.h", "engine/world_builder/world_wire_parts.h", "toridraw_alloc.h",
         "toridraw_animation.h", "toridraw_hsl16.h", "toridraw_model.h", "toridraw_scene.h", "toridraw_wire.h",
         "varp/varp_manager.h",
         "world/world.h"],
        SDK + ["TaskWorld", "WorldMaker_", "WorldBuilder_", "World_", "CacheProvider_", "ToriDraw_", "g_toridraw_allocator", "g_hsl16_to_pixel_table"],
    ),
    "kinds": (
        ["kinds/task_kinds", "kinds/task_archive_bytes", "kinds/task_sound_render", "kinds/task_sample_decode",
         "kinds/task_worldmap_decode", "kinds/task_model_decode", "kinds/task_sprite_decode",
         "kinds/task_sequence_decode", "kinds/task_skeletal_decode", "kinds/task_archive_read", "kinds/task_archive_unpack",
         "kinds/task_font_decode", "kinds/task_texture_decode", "kinds/task_worldmap_region",
         "kinds/task_song_unpack"],
        ["sealed", "flat", "profile", "world"],
        [MEM, "mem/torimem_toridraw.h", "toridraw_animation.h", "engine/toridraw_animation_from_rscache.h", "filelist.h",
         "datatypes/dat2_animaya.h", "datatypes/dat2_config_sequence.h", "datatypes/dat2_frame.h",
         "datatypes/dat2_framemap.h", "datatypes/dat2_texture.h", "datatypes/music_song.h", "datatypes/dat2_worldmap_geography.h", "mem/torimem_rscache.h", "unpack.h",
         "engine/texture_palette_bake.h",
         "datatypes/dat2_skeletalbase.h", "engine/png_decode.h", "engine/torirs_font_from_rscache.h", "engine/torirs_model_from_rscache.h",
         "engine/torirs_sprite_from_rscache.h",
         "engine/torirs_types.h"],
        SDK + ["TaskWorld", "TaskModelDecode_", "ToriRS_Model", "TaskSpriteDecode_", "TaskSequenceDecode_", "TaskSkeletalDecode_", "TaskArchiveRead_", "TaskArchiveUnpack_", "TaskFontDecode_", "TaskTextureDecode_", "TaskSongUnpack_", "TaskWorldMapRegion_", "g_rscache_allocator", "ToriRS_Texture", "ToriRS_Font", "TaskFlat_", "ToriDraw_Animation", "ToriDraw_AnimType", "ToriDraw_Skeletal",
               "g_toridraw_allocator", "ToriRS_Sprite", "TaskKinds", "TaskSoundRender_", "TaskSampleDecode_", "TaskWorldMapDecode_", "TaskArchiveBytes_", "RSCache_",
               "g_rscache", "PngDecode_"],
    ),
    "carrier_platform": (
        ["workers/task_carrier_platform"],
        ["carrier", "clock", "loop", "kinds", "library", "wire"],
        [MEM, "platform/platform_worker.h", "platform/platform_worker_thread.h"],
        SDK + ["TaskLoop_", "TaskPort_", "TaskKinds", "CacheLibrary_", "ToriPlatform_WorkerThread_", "TaskClock_", "TaskWire_"],
    ),
    # The one that knows the client's task queues; nothing above includes it. Its
    # task tables, and what asyncio.h defines in every file, are not const.
    "workers": (
        ["workers/task_workers", "workers/task_fetch"],
        ["hub", "carrier_platform", "kinds", "library"],
        [MEM, "task/asyncio.h", "io/io_door.h", "perf/long_frame.h", "platform/platform_worker_thread.h",
         "task/task_order.h"],
        SDK + ["Task", "CacheLibrary_", "ToriRS_", "RSCache_", "ToriPlatform_WorkerThread_", "LongFrame_", "g_long_frame", "_tlv_bootstrap", "vfprintf", "snprintf", "getenv"],
    ),
    "library_worker": (
        ["src:library/cache_library_worker"],
        ["clock", "library", "workers"],
        [MEM, "engine/asset_cache_loaders.h", "engine/cache_provider.h", "engine/dat2/dat2_buildcache.h",
         "engine/dat2/dat2_tasks.h", "platform/platform_worker_io.h"],
        SDK + ["CacheLibrary", "TaskClock_", "TaskPort_", "TaskWorkers_", "CacheProvider_", "Assets_", "AssetCache_", "Dat2BuildCache_",
               "dat2_buildcache_", "CreateTask_", "ToriRS_", "Task", "WorldGatherOut_", "RSCache_", "ToriPlatform_", "snprintf", "getenv"],
    ),
}
# Of src/task too, and no module of this map: the client's queues, which every part above uses (check-layers judges
# them): what a task is, the runner of a queue, what a task waits on, and what they measure.
QUEUES = {f"task/{file}" for file in (
    "asyncio.h", "asyncio_abi.c", "task_order.h", "task_profiling.h", "task_runner.h", "task_runner_profiling.h",
    "task_runner_telemetry.h", "task_trigger.c", "task_trigger.h")}
STATICS_EXEMPT = {"workers", "library", "library_worker"}
CC = os.environ.get("CC", "cc").split()
FLAGS = ["-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-D_GNU_SOURCE"]
LIBC_OK = re.compile(r"^_*(mem\w+|str\w+|assert\w*|abort|__assert\w*|__stack_chk\w*|bzero|\w+_chk|dyld_stub\w*|_*stderrp?|fprintf|__chkstk\w*)$")


def path_of(file):
    """A row's file under src: src/task's own, or "src:" and where it is."""
    return file[4:] if file.startswith("src:") else f"task/{file}"


def closure(name):
    seen = []

    def visit(module):
        for used in (MODULES.get(module) or BOUND[module])[1]:
            visit(used)
        if module not in seen:
            seen.append(module)

    visit(name)
    return seen


def files_of(name):
    return (MODULES.get(name) or BOUND[name])[0]


def sources(src, name):
    found = [f"{src}/{path_of(file)}.c" for file in files_of(name)]
    return [path for path in found if os.path.exists(path)]


def include_faults(src, name):
    row = MODULES.get(name) or BOUND[name]
    allowed = {f"{path_of(file)}.h" for used in closure(name) for file in files_of(used)} | set(row[2])
    faults = []
    for file in row[0]:
        for suffix in (".h", ".c"):
            path = f"{src}/{path_of(file)}{suffix}"
            if not os.path.exists(path):
                continue
            for header in re.findall(r'^\s*#\s*include\s+"([^"]+)"', open(path).read(), re.M):
                if header not in allowed:
                    faults.append(f"includes: {path_of(file)}{suffix} includes {header}, which {name} does not declare")
    return faults


def compile_object(src, real, path, out):
    includes = [f"-I{src}"] + ([f"-I{real}"] if real != src else [])
    includes += [f"-I{real}/..", f"-I{real}/../3rd/rscache/include", f"-I{real}/../3rd/rscache/src", f"-I{real}/../3rd/toridraw", f"-I{real}/../3rd/hmap", f"-I{real}/../3rd/trspk"]
    return subprocess.run([*CC, *FLAGS, *includes, "-c", path, "-o", out], capture_output=True, text=True)


def static_faults(objects):
    faults = []
    for path in objects:
        for line in subprocess.run(["nm", path], capture_output=True, text=True).stdout.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] in "dDbBC" and not re.match(r"^(l_|L|ltmp|\.)", parts[2]):
                faults.append(f"statics: {os.path.basename(path)} holds mutable data: {parts[2]}")
    return faults


def symbol_faults(name, objects):
    prefixes = BOUND[name][3]
    faults = []
    for path in objects:
        for line in subprocess.run(["nm", "-u", path], capture_output=True, text=True).stdout.splitlines():
            symbol = line.split()[-1] if line.split() else ""
            plain = symbol[1:] if sys.platform == "darwin" and symbol.startswith("_") else symbol
            if symbol and not any(plain.startswith(prefix) for prefix in prefixes) and not LIBC_OK.match(symbol):
                faults.append(f"links: {os.path.basename(path)} reaches {plain}, which {name} does not declare")
    return faults


def check(src, real, name, tmp):
    faults = include_faults(src, name)
    for file in files_of(name):
        if not os.path.exists(f"{src}/{path_of(file)}.h") and not os.path.exists(f"{src}/{path_of(file)}.c"):
            faults.append(f"files: {path_of(file)} is declared and is not there")
    objects = []
    for path in sources(src, name):
        out = f"{tmp}/{name}_{os.path.basename(path)[:-2]}.o"
        built = compile_object(src, real, path, out)
        if built.returncode:
            return name, faults + [f"compile: {built.stderr[-600:]}"], "-"
        if built.stderr:
            faults.append(f"warnings: {built.stderr[-600:]}")
        objects.append(out)
    if name not in STATICS_EXEMPT:
        faults += static_faults(objects)
    if name in BOUND:
        return name, faults + symbol_faults(name, objects), "held to its symbols"
    test = f"{src}/task/test/task_{name}_test.c"
    if not os.path.exists(test):
        if objects and name != "hub":
            faults.append(f"test: {name} has none")
        return name, faults, "types only" if not objects else "tested by test-task-sim"
    exe = f"{tmp}/{name}_test"
    linked = [path for used in closure(name) for path in sources(src, used)]
    includes = [f"-I{src}"] + ([f"-I{real}"] if real != src else []) + [f"-I{real}/.."]
    built = subprocess.run(
        [*CC, *FLAGS, *includes, "-o", exe, test, *linked, f"{real}/mem/torirs_mem.c", "-lpthread"],
        capture_output=True, text=True)
    if built.returncode:
        return name, faults + [f"links: {name}'s test does not link alone: {built.stderr[-600:]}"], "-"
    ran = subprocess.run([exe], capture_output=True, text=True, timeout=60)
    if ran.returncode:
        faults.append(f"test: {ran.stdout[-600:]}{ran.stderr[-300:]}")
    return name, faults, "tested alone"


def check_all(src, real, names=None):
    result = {}
    with tempfile.TemporaryDirectory() as tmp, concurrent.futures.ThreadPoolExecutor(4) as pool:
        for name, faults, how in pool.map(lambda module: check(src, real, module, tmp),
                                          names or [*MODULES, *BOUND]):
            result[name] = (faults, how)
    return result


def self_test(real):
    breaks = [
        ("an include that is not declared", "desk", "task_desk.c", "includes:",
         lambda text: '#include "task/task_loop.h"\n' + text),
        ("a call to a module that is not declared", "port", "task_port.c", "links:",
         lambda text: text + '\nvoid* TaskIdMap_Get(void const*, unsigned long long);\n'
                             'void* TaskPort_Peek(void const* map);\n'
                             'void* TaskPort_Peek(void const* map) { return TaskIdMap_Get(map, 1); }\n'),
        ("a mutable static", "dispatch", "task_dispatch.c", "statics:",
         lambda text: text + "\nint TaskDispatch_Calls(void);\nint TaskDispatch_Calls(void) { static int calls; return ++calls; }\n"),
    ]
    missed = 0
    for what, name, file, expected, change in breaks:
        with tempfile.TemporaryDirectory() as tmp:
            shutil.copytree(f"{real}/task", f"{tmp}/src/task")
            path = f"{tmp}/src/task/{file}"
            text = open(path).read()
            open(path, "w").write(change(text))
            faults, _ = check_all(f"{tmp}/src", real, [name])[name]
            caught = [fault for fault in faults if fault.startswith(expected)]
            missed += not caught
            print(f"  {'caught' if caught else 'MISSED'}: {what}: {caught[0].splitlines()[0][:150] if caught else faults}")
    return missed


def main():
    src = os.path.abspath(sys.argv[1])
    if "--graph" in sys.argv:
        for name in [*MODULES, *BOUND]:
            print(f"{name:17} uses {', '.join((MODULES.get(name) or BOUND[name])[1]) or 'nothing'}")
        return 0
    if "--self-test" in sys.argv:
        return 1 if self_test(src) else 0
    total = 0
    known = {f"{path_of(file)}{suffix}" for name in [*MODULES, *BOUND] for file in files_of(name) for suffix in (".c", ".h")}
    for folder in ("task/", "task/kinds/", "task/workers/", "library/"):
        for file in sorted(os.listdir(f"{src}/{folder}")):
            if file.endswith((".c", ".h")) and folder + file not in known | QUEUES:
                print(f"{folder}{file} belongs to no module")
                total += 1
    for name, (faults, how) in check_all(src, src).items():
        used = ", ".join(module for module in closure(name) if module != name) or "nothing"
        print(f"  {name:17} {how:24} links: {used}")
        total += len(faults)
        for fault in faults:
            print(f"      {fault}")
    print(f"total {total}")
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
