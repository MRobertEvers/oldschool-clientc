#!/usr/bin/env python3
"""The coop runtime's module map, and its proof (make -C src check-coop-modules).

For each module of src/coop, from the row that declares it:
  includes  its files include only what the row lists;
  links     its test links with those modules and src/mem alone, so a hidden
            dependency is an unresolved symbol; a module that needs libraries to
            run is held to a list of symbol prefixes instead;
  statics   its objects hold no mutable data;
  test      its test passes.

  coop_modules.py <src>              check, one line a module
  coop_modules.py <src> --graph      print the map
  coop_modules.py <src> --self-test  break a throwaway copy three ways; each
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
SDK = ["ToriMem_", "CoopParcel_", "CoopLayout_"]

# name: (files, modules it may use, other headers it may include)
MODULES = {
    "parcel": (["coop_parcel"], [], [MEM]),
    "flat": (["coop_flat"], ["parcel"], []),
    "idmap": (["coop_idmap"], [], [MEM]),
    "port": (["coop_port"], ["parcel"], [MEM]),
    "archive": (["coop_archive"], ["idmap", "port"], [MEM]),
    "sealed": (["coop_sealed"], ["port"], []),
    "loop": (["coop_loop"], ["archive", "idmap", "port", "sealed"], [MEM]),
    "desk": (["coop_desk"], ["idmap", "port"], [MEM]),
    "dispatch": (["coop_dispatch"], ["idmap", "port", "sealed"], [MEM]),
    "store": (["coop_store"], ["idmap", "port"], [MEM]),
    "carrier": (["coop_carrier"], ["port"], []),
    "hub": (["coop_hub"], ["carrier", "desk", "dispatch", "loop", "store"], []),
}
# Modules that need libraries to run: the symbols they may reach.
# name: (files, modules, other headers, symbol prefixes)
BOUND = {
    "kinds": (
        ["kinds/coop_kinds", "kinds/coop_archive_bytes", "kinds/coop_sound_render", "kinds/coop_sample_decode",
         "kinds/coop_worldmap_decode", "kinds/coop_model_decode", "kinds/coop_sprite_decode",
         "kinds/coop_sequence_decode", "kinds/coop_archive_read",
         "kinds/coop_font_decode", "kinds/coop_texture_decode", "kinds/coop_worldmap_region",
         "kinds/coop_song_unpack"],
        ["sealed", "flat"],
        [MEM, "mem/torimem_toridraw.h", "toridraw_animation.h", "engine/toridraw_animation_from_rscache.h", "filelist.h",
         "datatypes/dat2_animaya.h", "datatypes/dat2_config_sequence.h", "datatypes/dat2_frame.h",
         "datatypes/dat2_framemap.h", "datatypes/dat2_texture.h", "datatypes/music_song.h", "datatypes/dat2_worldmap_geography.h", "mem/torimem_rscache.h",
         "engine/texture_palette_bake.h",
         "datatypes/dat2_skeletalbase.h", "engine/png_decode.h", "engine/torirs_font_from_rscache.h", "engine/torirs_model_from_rscache.h",
         "engine/torirs_sprite_from_rscache.h",
         "engine/torirs_types.h",
         "taskworker/taskworker_profile.h"],
        SDK + ["CoopModelDecode_", "ToriRS_Model", "CoopSpriteDecode_", "CoopSequenceDecode_", "CoopArchiveRead_", "CoopFontDecode_", "CoopTextureDecode_", "CoopSongUnpack_", "CoopWorldMapRegion_", "g_rscache_allocator", "ToriRS_Texture", "ToriRS_Font", "CoopFlat_", "ToriDraw_Animation", "ToriDraw_AnimType", "ToriDraw_SkeletalAnim",
               "g_toridraw_allocator", "ToriRS_Sprite", "Coop_", "CoopSoundRender_", "CoopSampleDecode_", "CoopWorldMapDecode_", "CoopArchiveBytes_", "RSCache_",
               "g_rscache", "PngDecode_"],
    ),
    "carrier_platform": (
        ["coop_carrier_platform"],
        ["carrier", "loop", "kinds"],
        [MEM, "platform/platform_worker.h", "platform/platform_worker_thread.h", "taskworker/taskworker.h"],
        SDK + ["CoopLoop_", "CoopPort_", "Coop_Kinds", "ToriPlatform_WorkerThread_", "TaskWorker_NowUs"],
    ),
    # The one that knows the client's task queues; nothing above includes it. Its
    # task tables, and what asyncio.h defines in every file, are not const.
    "bridge": (
        ["bridge/coop_bridge", "bridge/coop_fetch"],
        ["hub", "carrier_platform", "kinds"],
        [MEM, "asyncio.h", "platform/platform_worker_thread.h"],
        SDK + ["Coop", "ToriRS_", "RSCache_", "ToriPlatform_WorkerThread_", "snprintf", "getenv"],
    ),
}
STATICS_EXEMPT = {"bridge"}
CC = os.environ.get("CC", "cc").split()
FLAGS = ["-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-D_GNU_SOURCE"]
LIBC_OK = re.compile(r"^_*(mem\w+|str\w+|assert\w*|abort|__assert\w*|__stack_chk\w*|bzero|\w+_chk|dyld_stub\w*|_*stderrp?|fprintf|__chkstk\w*)$")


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
    found = [f"{src}/coop/{file}.c" for file in files_of(name)]
    return [path for path in found if os.path.exists(path)]


def include_faults(src, name):
    row = MODULES.get(name) or BOUND[name]
    allowed = {f"coop/{file}.h" for used in closure(name) for file in files_of(used)} | set(row[2])
    faults = []
    for file in row[0]:
        for suffix in (".h", ".c"):
            path = f"{src}/coop/{file}{suffix}"
            if not os.path.exists(path):
                continue
            for header in re.findall(r'^\s*#\s*include\s+"([^"]+)"', open(path).read(), re.M):
                if header not in allowed:
                    faults.append(f"includes: coop/{file}{suffix} includes {header}, which {name} does not declare")
    return faults


def compile_object(src, real, path, out):
    includes = [f"-I{src}"] + ([f"-I{real}"] if real != src else [])
    includes += [f"-I{real}/..", f"-I{real}/../3rd/rscache/include", f"-I{real}/../3rd/rscache/src", f"-I{real}/../3rd/toridraw"]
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
        if not os.path.exists(f"{src}/coop/{file}.h") and not os.path.exists(f"{src}/coop/{file}.c"):
            faults.append(f"files: coop/{file} is declared and is not there")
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
    test = f"{src}/coop/test/coop_{name}_test.c"
    if not os.path.exists(test):
        if objects and name != "hub":
            faults.append(f"test: {name} has none")
        return name, faults, "types only" if not objects else "tested by test-coop-sim"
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
        ("an include that is not declared", "desk", "coop_desk.c", "includes:",
         lambda text: '#include "coop/coop_loop.h"\n' + text),
        ("a call to a module that is not declared", "port", "coop_port.c", "links:",
         lambda text: text + '\nvoid* CoopIdMap_Get(void const*, unsigned long long);\n'
                             'void* CoopPort_Peek(void const* map);\n'
                             'void* CoopPort_Peek(void const* map) { return CoopIdMap_Get(map, 1); }\n'),
        ("a mutable static", "dispatch", "coop_dispatch.c", "statics:",
         lambda text: text + "\nint CoopDispatch_Calls(void);\nint CoopDispatch_Calls(void) { static int calls; return ++calls; }\n"),
    ]
    missed = 0
    for what, name, file, expected, change in breaks:
        with tempfile.TemporaryDirectory() as tmp:
            shutil.copytree(f"{real}/coop", f"{tmp}/src/coop")
            path = f"{tmp}/src/coop/{file}"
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
    known = {f"{file}{suffix}" for name in [*MODULES, *BOUND] for file in files_of(name) for suffix in (".c", ".h")}
    for folder in ("", "kinds/", "bridge/"):
        for file in sorted(os.listdir(f"{src}/coop/{folder}")):
            if file.endswith((".c", ".h")) and folder + file not in known:
                print(f"coop/{folder}{file} belongs to no module")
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
